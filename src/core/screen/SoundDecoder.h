// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 5 ms 48 kHz stereo Opus decoder with REDUNDANT packet recovery, bounded PLC,
// zero-alloc state reset, adaptive jitter depth, and 1 ms crossfade on skip.

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ViewerLink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

struct OpusDecoder;

namespace dish::screen {

struct OpusDecoderFree {
    void operator()(::OpusDecoder* decoder) const noexcept;
};

class SoundDecoder {
  public:
    static constexpr std::uint32_t kMostConcealed = 6U;
    static constexpr std::uint32_t kPauseUs = 100'000U;
    static constexpr std::uint32_t kSteadyPackets = 400U; // 2 s
    static constexpr std::size_t kSpareFrames = kSoundPacketFrames * 2;

    explicit SoundDecoder(PlaybackBuffer& buffer);
    ~SoundDecoder();

    SoundDecoder(const SoundDecoder&) = delete;
    SoundDecoder& operator=(const SoundDecoder&) = delete;

    bool isReady() const noexcept { return decoder_ != nullptr && fresh_ != nullptr; }

    void take(const SoundPacket& packet) noexcept;
    void forget() noexcept;

    std::uint32_t depthFrames() const noexcept { return depth_; }
    std::uint64_t concealed() const noexcept { return concealed_; }
    std::uint64_t skipped() const noexcept { return skipped_; }

  private:
    using Samples = std::array<std::int16_t, kSoundPacketFrames * kSoundChannels>;

    void startOver() noexcept;
    void decode(const std::uint8_t* packet, std::size_t len) noexcept;
    void add(Samples& samples) noexcept;
    void adapt(const SoundPacket& packet) noexcept;
    void setDepth(std::uint32_t frames) noexcept;
    void setLeastDepth(std::uint32_t frames) noexcept;

    PlaybackBuffer& buffer_;
    std::unique_ptr<::OpusDecoder, OpusDecoderFree> decoder_;
    std::unique_ptr<::OpusDecoder, OpusDecoderFree> fresh_;
    Samples samples_{};
    Samples skippedSamples_{};
    bool hasSkipped_ = false;
    std::uint32_t next_ = 0U;
    std::uint32_t lastSendUs_ = 0U;
    std::uint32_t dryBefore_ = 0U;
    std::uint32_t steady_ = 0U;
    std::uint32_t leastDepth_ = PlaybackBuffer::kMinDepthFrames;
    std::uint32_t depth_ = PlaybackBuffer::kMinDepthFrames;
    std::uint64_t concealed_ = 0U;
    std::uint64_t skipped_ = 0U;
};

} // namespace dish::screen
