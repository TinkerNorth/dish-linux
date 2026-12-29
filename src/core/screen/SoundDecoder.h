// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 5 ms 48 kHz Opus decoder supporting 2.0 stereo (elementary Opus) and 5.1/7.1
// surround (RFC 7845 Mapping Family 1 Opus Multistream remapped directly to
// OS/PipeWire/ALSA channel order), plus optional uncompressed PCM16 wired LAN
// packets, REDUNDANT packet recovery, bounded PLC, zero-alloc state reset,
// adaptive jitter depth, and 1 ms crossfade on skip.

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ViewerLink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

struct OpusDecoder;
struct OpusMSDecoder;

namespace dish::screen {

struct OpusDecoderFree {
    void operator()(::OpusDecoder* decoder) const noexcept;
};

struct OpusMsDecoderFree {
    void operator()(::OpusMSDecoder* decoder) const noexcept;
};

// In-place Vorbis/Opus surround channel order -> OS/PipeWire/ALSA channel order:
//   5.1: [FL, FC, FR, RL, RR, LFE] -> [FL, FR, FC, LFE, RL, RR]
//   7.1: [FL, FC, FR, SL, SR, RL, RR, LFE] -> [FL, FR, FC, LFE, RL, RR, SL, SR]
void remapVorbisSurroundToOsOrder(std::int16_t* interleaved, std::size_t frames,
                                  std::size_t channels) noexcept;

class SoundDecoder {
  public:
    static constexpr std::uint32_t kMostConcealed = 6U;
    static constexpr std::uint32_t kPauseUs = 100'000U;
    static constexpr std::uint32_t kSteadyPackets = 400U; // 2 s
    static constexpr std::size_t kSpareFrames = kSoundPacketFrames * 2;

    explicit SoundDecoder(PlaybackBuffer& buffer, std::size_t channels = kSoundChannels);
    ~SoundDecoder();

    SoundDecoder(const SoundDecoder&) = delete;
    SoundDecoder& operator=(const SoundDecoder&) = delete;

    std::size_t channels() const noexcept { return channels_; }

    // Switches active channel count live (2.0 <-> 5.1 <-> 7.1) across the
    // pre-allocated 3-bank Opus decoder pool with ZERO heap allocations.
    // Safe only when audio callback is stopped or reconfigured alongside
    // `buffer_.setChannels(newChannels)`.
    bool reconfigureChannels(std::size_t newChannels) noexcept;

    bool isReady() const noexcept {
        if (channels_ == 8U) { return msDecoder71_ != nullptr; }
        if (channels_ == 6U) { return msDecoder51_ != nullptr; }
        return decoder_ != nullptr;
    }

    void take(const SoundPacket& packet) noexcept;
    void forget() noexcept;

    std::uint32_t depthFrames() const noexcept { return depth_; }
    std::uint64_t concealed() const noexcept { return concealed_; }
    std::uint64_t skipped() const noexcept { return skipped_; }

  private:
    using Samples = std::array<std::int16_t, kMaxSoundPacketFrames * kMaxSoundChannels>;

    ::OpusMSDecoder* activeMsDecoder() const noexcept {
        if (channels_ == 8U) { return msDecoder71_.get(); }
        if (channels_ == 6U) { return msDecoder51_.get(); }
        return nullptr;
    }

    void startOver() noexcept;
    void decode(const std::uint8_t* packet, std::size_t len) noexcept;
    void decodePcm16(const std::uint8_t* data, std::size_t len) noexcept;
    void add(Samples& samples, std::size_t frames) noexcept;
    void adapt(const SoundPacket& packet) noexcept;
    void setDepth(std::uint32_t frames) noexcept;
    void setLeastDepth(std::uint32_t frames) noexcept;

    PlaybackBuffer& buffer_;
    std::size_t channels_ = kSoundChannels;
    std::unique_ptr<::OpusDecoder, OpusDecoderFree> decoder_;
    std::unique_ptr<::OpusMSDecoder, OpusMsDecoderFree> msDecoder51_;
    std::unique_ptr<::OpusMSDecoder, OpusMsDecoderFree> msDecoder71_;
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
