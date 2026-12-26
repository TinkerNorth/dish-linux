// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/SoundDecoder.h"

#include "core/screen/ScreenWire.h"

#include <opus.h>

#include <algorithm>
#include <cstring>

namespace dish::screen {

namespace {

constexpr std::size_t kJoinFrames = 48; // 1 ms crossfade at 48 kHz

::OpusDecoder* makeOpusDecoder() noexcept {
    int error = OPUS_OK;
    return opus_decoder_create(static_cast<opus_int32>(kSoundRateHz),
                               static_cast<int>(kSoundChannels), &error);
}

} // namespace

void OpusDecoderFree::operator()(::OpusDecoder* decoder) const noexcept {
    opus_decoder_destroy(decoder);
}

SoundDecoder::SoundDecoder(PlaybackBuffer& buffer)
    : buffer_(buffer), decoder_(makeOpusDecoder()), fresh_(makeOpusDecoder()) {}

SoundDecoder::~SoundDecoder() = default;

void SoundDecoder::take(const SoundPacket& packet) noexcept {
    if (!isReady()) { return; }
    if (next_ != 0U && packet.seq != next_ && !isNewer32(packet.seq, next_)) { return; }
    const std::uint32_t asked =
        buffer_.mostAskedFrames() + static_cast<std::uint32_t>(kSoundPacketFrames);
    if (asked > leastDepth_) { setLeastDepth(asked); }
    adapt(packet);
    const std::uint32_t missing = next_ == 0U ? 0U : (packet.seq - next_);
    const std::uint8_t* primary = packet.bytes.data();
    if (missing > kMostConcealed) {
        startOver();
    } else if (missing != 0U) {
        const std::uint32_t copied = packet.previousBytes != 0U ? 1U : 0U;
        for (std::uint32_t i = copied; i < missing; ++i) {
            decode(nullptr, 0U);
            ++concealed_;
        }
        if (copied != 0U) { decode(primary + packet.primaryBytes, packet.previousBytes); }
    }
    decode(primary, packet.primaryBytes);
    next_ = packet.seq + 1U;
}

void SoundDecoder::forget() noexcept {
    next_ = 0U;
    hasSkipped_ = false;
    dryBefore_ = buffer_.timesDry();
    if (isReady()) { startOver(); }
}

void SoundDecoder::startOver() noexcept {
    std::memcpy(decoder_.get(), fresh_.get(),
                static_cast<std::size_t>(opus_decoder_get_size(static_cast<int>(kSoundChannels))));
}

void SoundDecoder::decode(const std::uint8_t* packet, std::size_t len) noexcept {
    const int frames = opus_decode(decoder_.get(), packet, static_cast<opus_int32>(len),
                                   samples_.data(), static_cast<int>(kSoundPacketFrames), 0);
    if (frames == static_cast<int>(kSoundPacketFrames)) { add(samples_); }
}

void SoundDecoder::add(Samples& samples) noexcept {
    if (buffer_.waitingFrames() >= static_cast<std::size_t>(depth_) + kSpareFrames) {
        if (!hasSkipped_) { skippedSamples_ = samples; }
        hasSkipped_ = true;
        ++skipped_;
        return;
    }
    if (hasSkipped_) {
        hasSkipped_ = false;
        for (std::size_t i = 0; i < kJoinFrames * kSoundChannels; ++i) {
            const auto in = static_cast<std::int32_t>(i / kSoundChannels);
            const auto whole = static_cast<std::int32_t>(kJoinFrames);
            const std::int32_t mixed = (samples[i] * in) + (skippedSamples_[i] * (whole - in));
            samples[i] = static_cast<std::int16_t>(mixed / whole);
        }
    }
    buffer_.add(samples.data(), kSoundPacketFrames);
}

void SoundDecoder::adapt(const SoundPacket& packet) noexcept {
    const std::uint32_t dry = buffer_.timesDry();
    const bool ranDry = dry != dryBefore_;
    const bool paused = next_ == 0U || (packet.sendTimeUs - lastSendUs_) >= kPauseUs;
    dryBefore_ = dry;
    lastSendUs_ = packet.sendTimeUs;
    if (ranDry && !paused) {
        steady_ = 0U;
        setDepth(depth_ + static_cast<std::uint32_t>(kSoundPacketFrames));
        return;
    }
    if (++steady_ < kSteadyPackets) { return; }
    steady_ = 0U;
    setDepth(depth_ > kSoundPacketFrames ? (depth_ - static_cast<std::uint32_t>(kSoundPacketFrames))
                                         : 0U);
}

void SoundDecoder::setDepth(std::uint32_t frames) noexcept {
    depth_ =
        std::clamp(frames, leastDepth_, std::max(leastDepth_, PlaybackBuffer::kMaxDepthFrames));
    buffer_.want(depth_);
}

void SoundDecoder::setLeastDepth(std::uint32_t frames) noexcept {
    leastDepth_ = std::max(frames, PlaybackBuffer::kMinDepthFrames);
    setDepth(std::max(depth_, leastDepth_));
}

} // namespace dish::screen
