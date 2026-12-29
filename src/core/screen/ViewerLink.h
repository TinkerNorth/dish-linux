// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free cross-thread links and counters connecting MediaReceive,
// VideoDecode, ScreenAudio, and GUI inspection threads. Zero mutexes.

#pragma once

#include "core/screen/BulkSpscRing.h"
#include "core/screen/FrameStore.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dish::screen {

struct StreamOffer {
    std::uint32_t streamId = 0U;
    MediaCipher cipher = MediaCipher::ChaCha20Poly1305;
    std::uint32_t maxFrameBytes = 0U; // 0 for sound-only stream
    std::uint32_t reportEveryFrames = 1U;
    // Nominal frame interval in us (0 when sound-only or unknown -> defaults to 16,667 us).
    std::uint32_t frameIntervalUs = 16'667U;
    bool hdr10 = false;
    std::uint8_t audioChannels = 2U;
};

struct DecodedFrame {
    std::uint32_t frame = 0U;
    bool shown = false;
    std::uint64_t atUs = 0U;
};

struct DecoderLink {
    static constexpr std::size_t kDecodedCapacity = 256;

    BulkSpscRing<ReadyFrame, FrameStore::kSlots * 2> ready;
    BulkSpscRing<std::uint8_t, FrameStore::kSlots * 2> givenBack;
    BulkSpscRing<DecodedFrame, kDecodedCapacity> decoded;

    // Incremented by the decoder thread whenever it resets / loses reference state.
    std::atomic<std::uint32_t> life{0U};
    // True while a surface + decoder can accept a keyframe.
    std::atomic<bool> takesKeyframe{false};
    // M6 BEHIND flag, written before pushing the DecodedFrame that decided it.
    std::atomic<bool> behind{false};
    // M7 rolling mean per-picture decode time in 10 us units (0 when unmeasured).
    std::atomic<std::uint16_t> decode10us{0U};
};

struct SoundPacket {
    std::uint32_t seq = 0U;
    std::uint32_t sendTimeUs = 0U;
    std::uint16_t primaryBytes = 0U;
    std::uint16_t previousBytes = 0U;
    std::uint8_t channels = 0U;
    bool pcm16 = false;
    std::array<std::uint8_t, kMaxSoundPacketBytes> bytes{};
};

struct SoundLink {
    static constexpr std::size_t kPackets = 32;

    BulkSpscRing<SoundPacket, kPackets> packets;
};

inline constexpr std::uint64_t kUnknownUs = UINT64_MAX;

// Lock-free seqlock mailbox carrying Protocol 7 hardware cursor updates
// (both 13-byte standard shape IDs and up to 64x64 RGBA8 custom shapes with
// hotspot) from MediaReceive to the GUI thread. Zero locks, zero allocs.
struct CursorShapeSnapshot {
    static constexpr std::size_t kMaxRgbaBytes = std::size_t{64U} * 64U * 4U;

    bool active = false;
    bool visible = false;
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint16_t shapeGen = 0U;
    std::uint8_t standardShapeId = kCursorStandardArrow;
    bool isCustomRgba = false;
    std::uint16_t width = 0U;
    std::uint16_t height = 0U;
    std::uint16_t hotspotX = 0U;
    std::uint16_t hotspotY = 0U;
    std::uint32_t rgbaBytes = 0U;
    std::array<std::uint8_t, kMaxRgbaBytes> rgba{};
};

// Wait-free 3-slot triple-buffered mailbox carrying Protocol 7 hardware cursor
// updates (13-byte standard shape IDs and up to 64x64 RGBA8 custom shapes with
// hotspot) from MediaReceive to the GUI thread. Uses acquire/release atomic
// exchange only (zero locks, zero heap allocs, zero atomic_thread_fence, TSan-clean).
class CursorMailbox {
  public:
    CursorMailbox() noexcept = default;
    CursorMailbox(const CursorMailbox&) = delete;
    CursorMailbox& operator=(const CursorMailbox&) = delete;

    // Single producer (MediaReceive or stopped-stream reset). Zero locks, zero allocs.
    void publishStandard(bool visible, std::int16_t x, std::int16_t y, std::uint16_t shapeGen,
                         std::uint8_t standardShapeId) noexcept {
        producerState_.active = true;
        producerState_.visible = visible;
        producerState_.x = x;
        producerState_.y = y;
        producerState_.shapeGen = shapeGen;
        producerState_.standardShapeId = standardShapeId;
        producerState_.isCustomRgba = false;
        producerState_.width = 0U;
        producerState_.height = 0U;
        producerState_.hotspotX = 0U;
        producerState_.hotspotY = 0U;
        producerState_.rgbaBytes = 0U;
        commitMetadataOnly();
    }

    void publishCustomRgba(bool visible, std::int16_t x, std::int16_t y, std::uint16_t shapeGen,
                           std::uint16_t width, std::uint16_t height, std::uint16_t hotspotX,
                           std::uint16_t hotspotY, const std::uint8_t* rgba,
                           std::size_t rgbaLen) noexcept {
        if (rgba == nullptr || rgbaLen == 0U || rgbaLen > CursorShapeSnapshot::kMaxRgbaBytes) {
            return;
        }
        producerState_.active = true;
        producerState_.visible = visible;
        producerState_.x = x;
        producerState_.y = y;
        producerState_.shapeGen = shapeGen;
        producerState_.standardShapeId = kCursorStandardCustom;
        producerState_.isCustomRgba = true;
        producerState_.width = width;
        producerState_.height = height;
        producerState_.hotspotX = hotspotX;
        producerState_.hotspotY = hotspotY;
        producerState_.rgbaBytes = static_cast<std::uint32_t>(rgbaLen);

        CursorShapeSnapshot& dst = slots_[producerSlot_];
        copyMetadata(dst, producerState_);
        std::memcpy(dst.rgba.data(), rgba, rgbaLen);
        swapProducer();
    }

    void publishPositionOnly(bool visible, std::int16_t x, std::int16_t y) noexcept {
        producerState_.active = true;
        producerState_.visible = visible;
        producerState_.x = x;
        producerState_.y = y;
        // Preserve custom shapeGen/dimensions without copying 16 KiB RGBA again
        // (consumer caches custom QCursor by shapeGen).
        CursorShapeSnapshot& dst = slots_[producerSlot_];
        copyMetadata(dst, producerState_);
        dst.rgbaBytes = 0U;
        swapProducer();
    }

    void clear() noexcept {
        producerState_ = CursorShapeSnapshot{};
        commitMetadataOnly();
    }

    std::uint32_t version() const noexcept { return version_.load(std::memory_order_acquire); }

    // Single consumer (GUI thread). Wait-free, TSan-clean.
    bool read(CursorShapeSnapshot& out) const noexcept {
        const std::uint32_t cur = shared_.load(std::memory_order_acquire);
        if ((cur & kFreshFlag) != 0U) {
            const std::uint32_t prev =
                shared_.exchange(consumerSlot_ & kSlotMask, std::memory_order_acq_rel);
            consumerSlot_ = prev & kSlotMask;
        }
        const CursorShapeSnapshot& src = slots_[consumerSlot_];
        copyMetadata(out, src);
        const std::uint32_t n =
            (src.isCustomRgba && src.rgbaBytes <= CursorShapeSnapshot::kMaxRgbaBytes)
                ? src.rgbaBytes
                : 0U;
        out.rgbaBytes = n;
        if (n > 0U) { std::memcpy(out.rgba.data(), src.rgba.data(), n); }
        return true;
    }

  private:
    static constexpr std::uint32_t kSlotMask = 0x03U;
    static constexpr std::uint32_t kFreshFlag = 0x04U;

    static void copyMetadata(CursorShapeSnapshot& dst, const CursorShapeSnapshot& src) noexcept {
        dst.active = src.active;
        dst.visible = src.visible;
        dst.x = src.x;
        dst.y = src.y;
        dst.shapeGen = src.shapeGen;
        dst.standardShapeId = src.standardShapeId;
        dst.isCustomRgba = src.isCustomRgba;
        dst.width = src.width;
        dst.height = src.height;
        dst.hotspotX = src.hotspotX;
        dst.hotspotY = src.hotspotY;
        dst.rgbaBytes = src.rgbaBytes;
    }

    void commitMetadataOnly() noexcept {
        CursorShapeSnapshot& dst = slots_[producerSlot_];
        copyMetadata(dst, producerState_);
        swapProducer();
    }

    void swapProducer() noexcept {
        const std::uint32_t packed = (producerSlot_ & kSlotMask) | kFreshFlag;
        const std::uint32_t prev = shared_.exchange(packed, std::memory_order_acq_rel);
        producerSlot_ = prev & kSlotMask;
        version_.fetch_add(1U, std::memory_order_release);
    }

    std::array<CursorShapeSnapshot, 3> slots_{};
    CursorShapeSnapshot producerState_{};
    std::uint32_t producerSlot_ = 0U;
    mutable std::uint32_t consumerSlot_ = 1U;
    mutable std::atomic<std::uint32_t> shared_{2U};
    std::atomic<std::uint32_t> version_{0U};
};

struct ViewerCounters {
    std::atomic<std::uint64_t> framesShown{0U};
    std::atomic<std::uint64_t> framesLost{0U};
    std::atomic<std::uint64_t> framesRepaired{0U};
    std::atomic<std::uint64_t> framesDropped{0U};
    std::atomic<std::uint64_t> roundTripUs{kUnknownUs};
    std::atomic<std::uint64_t> latencyUs{kUnknownUs};
    std::atomic<std::uint64_t> bitsPerSecond{0U};
    std::atomic<std::uint64_t> shownPerSecond{0U};
    std::atomic<std::uint64_t> heardUs{kUnknownUs};
    std::atomic<std::uint32_t> captureUs{0U};
    std::atomic<std::uint32_t> encodeUs{0U};
    std::atomic<std::uint32_t> hostQueueUs{0U};
    std::atomic<std::uint32_t> pipelineUs{0U};
    std::atomic<std::uint32_t> jitterUs{0U};
    std::atomic<std::int32_t> lossPerMillion{kLossUnmeasured};
    std::atomic<bool> hdr10Active{false};
    std::atomic<bool> cursorVisible{false};
    std::atomic<std::int16_t> cursorX{0};
    std::atomic<std::int16_t> cursorY{0};
    std::atomic<std::uint16_t> cursorShapeGen{0U};
    std::atomic<std::uint8_t> cursorStandardShape{0U};
    CursorMailbox cursorMailbox;
    std::atomic<std::uint32_t> endReason{0U};
    std::atomic<bool> ended{false};
    std::atomic<bool> cannotCapture{false};
    std::atomic<bool> decoderRunning{false};
    std::atomic<bool> decoderSpent{false};
    std::atomic<bool> behind{false};
    std::atomic<bool> pathLate{false};
    std::atomic<std::uint16_t> decode10us{0U};

    void reset() noexcept {
        constexpr auto kRelaxed = std::memory_order_relaxed;
        framesShown.store(0ULL, kRelaxed);
        framesLost.store(0ULL, kRelaxed);
        framesRepaired.store(0ULL, kRelaxed);
        framesDropped.store(0ULL, kRelaxed);
        roundTripUs.store(kUnknownUs, kRelaxed);
        latencyUs.store(kUnknownUs, kRelaxed);
        bitsPerSecond.store(0ULL, kRelaxed);
        shownPerSecond.store(0ULL, kRelaxed);
        heardUs.store(kUnknownUs, kRelaxed);
        captureUs.store(0U, kRelaxed);
        encodeUs.store(0U, kRelaxed);
        hostQueueUs.store(0U, kRelaxed);
        pipelineUs.store(0U, kRelaxed);
        jitterUs.store(0U, kRelaxed);
        lossPerMillion.store(kLossUnmeasured, kRelaxed);
        hdr10Active.store(false, kRelaxed);
        cursorVisible.store(false, kRelaxed);
        cursorX.store(0, kRelaxed);
        cursorY.store(0, kRelaxed);
        cursorShapeGen.store(0U, kRelaxed);
        cursorStandardShape.store(0U, kRelaxed);
        cursorMailbox.clear();
        endReason.store(0U, kRelaxed);
        ended.store(false, std::memory_order_release);
        cannotCapture.store(false, kRelaxed);
        decoderRunning.store(false, kRelaxed);
        decoderSpent.store(false, std::memory_order_release);
        behind.store(false, kRelaxed);
        pathLate.store(false, kRelaxed);
        decode10us.store(0U, kRelaxed);
    }
};

} // namespace dish::screen
