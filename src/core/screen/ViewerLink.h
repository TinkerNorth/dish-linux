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

namespace dish::screen {

struct StreamOffer {
    std::uint32_t streamId = 0U;
    MediaCipher cipher = MediaCipher::ChaCha20Poly1305;
    std::uint32_t maxFrameBytes = 0U; // 0 for sound-only stream
    std::uint32_t reportEveryFrames = 1U;
    // Nominal frame interval in us (0 when sound-only or unknown -> defaults to 16,667 us).
    std::uint32_t frameIntervalUs = 16'667U;
    bool hdr10 = false;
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
    bool pcm16 = false;
    std::array<std::uint8_t, kMaxSoundPacketBytes> bytes{};
};

struct SoundLink {
    static constexpr std::size_t kPackets = 32;

    BulkSpscRing<SoundPacket, kPackets> packets;
};

inline constexpr std::uint64_t kUnknownUs = UINT64_MAX;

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
