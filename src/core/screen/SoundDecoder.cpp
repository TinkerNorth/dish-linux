// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/SoundDecoder.h"

#include "core/Bits.h"
#include "core/screen/ScreenWire.h"

#include <opus.h>
#include <opus_multistream.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace dish::screen {

namespace {

constexpr std::size_t kJoinFrames = 48; // 1 ms crossfade at 48 kHz

::OpusDecoder* makeOpusDecoder() noexcept {
    int error = OPUS_OK;
    return opus_decoder_create(static_cast<opus_int32>(kSoundRateHz),
                               static_cast<int>(kSoundChannels), &error);
}

// RFC 7845 Mapping Family 1 surround multistream decoders writing directly in
// OS/PipeWire/ALSA channel order (avoiding a separate remap pass on Opus):
//   5.1 (4 streams, 2 coupled): streams = (FL,FR), (RL,RR), (FC), (LFE)
//       OS layout [FL, FR, FC, LFE, RL, RR] -> mapping {0, 1, 4, 5, 2, 3}
//   7.1 (5 streams, 3 coupled): streams = (FL,FR), (SL,SR), (RL,RR), (FC), (LFE)
//       OS layout [FL, FR, FC, LFE, RL, RR, SL, SR] -> mapping {0, 1, 6, 7, 4, 5, 2, 3}
::OpusMSDecoder* makeOpusMsDecoder(std::size_t channels) noexcept {
    int error = OPUS_OK;
    if (channels == 6U) {
        constexpr int kStreams51 = 4;
        constexpr int kCoupled51 = 2;
        constexpr std::array<unsigned char, 6> kMap51 = {0U, 1U, 4U, 5U, 2U, 3U};
        return opus_multistream_decoder_create(static_cast<opus_int32>(kSoundRateHz), 6, kStreams51,
                                               kCoupled51, kMap51.data(), &error);
    }
    if (channels == 8U) {
        constexpr int kStreams71 = 5;
        constexpr int kCoupled71 = 3;
        constexpr std::array<unsigned char, 8> kMap71 = {0U, 1U, 6U, 7U, 4U, 5U, 2U, 3U};
        return opus_multistream_decoder_create(static_cast<opus_int32>(kSoundRateHz), 8, kStreams71,
                                               kCoupled71, kMap71.data(), &error);
    }
    return nullptr;
}

} // namespace

void OpusDecoderFree::operator()(::OpusDecoder* decoder) const noexcept {
    opus_decoder_destroy(decoder);
}

void OpusMsDecoderFree::operator()(::OpusMSDecoder* decoder) const noexcept {
    opus_multistream_decoder_destroy(decoder);
}

void remapVorbisSurroundToOsOrder(std::int16_t* interleaved, std::size_t frames,
                                  std::size_t channels) noexcept {
    if (interleaved == nullptr || frames == 0U) { return; }
    if (channels == 6U) {
        // [FL, FC, FR, RL, RR, LFE] -> [FL, FR, FC, LFE, RL, RR]
        for (std::size_t f = 0; f < frames; ++f) {
            std::int16_t* s = interleaved + (f * 6U);
            const std::int16_t fl = s[0];
            const std::int16_t fc = s[1];
            const std::int16_t fr = s[2];
            const std::int16_t rl = s[3];
            const std::int16_t rr = s[4];
            const std::int16_t lfe = s[5];
            s[0] = fl;
            s[1] = fr;
            s[2] = fc;
            s[3] = lfe;
            s[4] = rl;
            s[5] = rr;
        }
    } else if (channels == 8U) {
        // [FL, FC, FR, SL, SR, RL, RR, LFE] -> [FL, FR, FC, LFE, RL, RR, SL, SR]
        for (std::size_t f = 0; f < frames; ++f) {
            std::int16_t* s = interleaved + (f * 8U);
            const std::int16_t fl = s[0];
            const std::int16_t fc = s[1];
            const std::int16_t fr = s[2];
            const std::int16_t sl = s[3];
            const std::int16_t sr = s[4];
            const std::int16_t rl = s[5];
            const std::int16_t rr = s[6];
            const std::int16_t lfe = s[7];
            s[0] = fl;
            s[1] = fr;
            s[2] = fc;
            s[3] = lfe;
            s[4] = rl;
            s[5] = rr;
            s[6] = sl;
            s[7] = sr;
        }
    }
}

SoundDecoder::SoundDecoder(PlaybackBuffer& buffer, std::size_t channels)
    : buffer_(buffer), channels_(clampSoundChannels(channels)) {
    // Pre-allocate all three decoder banks (2.0, 5.1, 7.1) at construction so
    // live channel transitions perform zero heap allocations on ScreenAudio.
    decoder_.reset(makeOpusDecoder());
    msDecoder51_.reset(makeOpusMsDecoder(6U));
    msDecoder71_.reset(makeOpusMsDecoder(8U));
}

SoundDecoder::~SoundDecoder() = default;

bool SoundDecoder::reconfigureChannels(std::size_t newChannels) noexcept {
    const std::size_t clamped = clampSoundChannels(newChannels);
    channels_ = clamped;
    next_ = 0U;
    hasSkipped_ = false;
    dryBefore_ = buffer_.timesDry();
    if (isReady()) { startOver(); }
    return isReady();
}

void SoundDecoder::take(const SoundPacket& packet) noexcept {
    bool switchedLayout = false;
    if (packet.channels != 0U) {
        const std::size_t targetCh = clampSoundChannels(packet.channels);
        if (targetCh != channels_) {
            // Standalone SoundDecoder callers (tests) may feed packets with a
            // new channel layout directly; ScreenAudioOutput::decodeLoop()
            // stops the backend and reconfigures both buffer_ and decoder_
            // before calling take() so this branch never runs concurrently
            // with an active audio callback (ERR-WIRE-17).
            buffer_.setChannels(targetCh);
            if (!reconfigureChannels(targetCh)) { return; }
            switchedLayout = true;
        }
    }
    if (!isReady()) { return; }
    if (next_ != 0U && packet.seq != next_ && !isNewer32(packet.seq, next_)) { return; }
    const std::uint32_t asked =
        buffer_.mostAskedFrames() + static_cast<std::uint32_t>(kSoundPacketFrames);
    if (asked > leastDepth_) { setLeastDepth(asked); }
    adapt(packet);
    if (packet.pcm16) {
        decodePcm16(packet.bytes.data(), packet.primaryBytes);
        next_ = packet.seq + 1U;
        return;
    }
    const std::uint32_t missing = next_ == 0U ? 0U : (packet.seq - next_);
    const std::uint8_t* primary = packet.bytes.data();
    if (missing > kMostConcealed) {
        startOver();
    } else if (missing != 0U) {
        // ERR-WIRE-20: never decode REDUNDANT payload across a channel switch.
        const std::uint32_t copied = (!switchedLayout && packet.previousBytes != 0U) ? 1U : 0U;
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
    if (channels_ > 2U) {
        if (::OpusMSDecoder* ms = activeMsDecoder(); ms != nullptr) {
            static_cast<void>(opus_multistream_decoder_ctl(ms, OPUS_RESET_STATE));
        }
    } else if (decoder_ != nullptr) {
        static_cast<void>(opus_decoder_ctl(decoder_.get(), OPUS_RESET_STATE));
    }
}

void SoundDecoder::decode(const std::uint8_t* packet, std::size_t len) noexcept {
    const int frames =
        channels_ > 2U
            ? opus_multistream_decode(activeMsDecoder(), packet, static_cast<opus_int32>(len),
                                      samples_.data(), static_cast<int>(kMaxSoundPacketFrames), 0)
            : opus_decode(decoder_.get(), packet, static_cast<opus_int32>(len), samples_.data(),
                          static_cast<int>(kMaxSoundPacketFrames), 0);
    if (frames > 0 && static_cast<std::size_t>(frames) <= kMaxSoundPacketFrames) {
        add(samples_, static_cast<std::size_t>(frames));
    }
}

void SoundDecoder::decodePcm16(const std::uint8_t* data, std::size_t len) noexcept {
    const std::size_t frameBytes = channels_ * sizeof(std::int16_t);
    if (data == nullptr || len < frameBytes) { return; }
    const std::size_t frames = std::min(len / frameBytes, kMaxSoundPacketFrames);
    const std::size_t sampleCount = frames * channels_;
    for (std::size_t i = 0; i < sampleCount; ++i) {
        samples_[i] = bits::asInt16(bits::loadLe16(data + (i * sizeof(std::int16_t))));
    }
    // ERR-WIRE-02: PCM16 wire order is unconditionally RFC 7845 Vorbis;
    // remap 5.1/7.1 to OS/PipeWire/ALSA channel order before playback.
    if (channels_ == 6U || channels_ == 8U) {
        remapVorbisSurroundToOsOrder(samples_.data(), frames, channels_);
    }
    add(samples_, frames);
}

void SoundDecoder::add(Samples& samples, std::size_t frames) noexcept {
    if (buffer_.waitingFrames() >= static_cast<std::size_t>(depth_) + kSpareFrames) {
        if (!hasSkipped_) { skippedSamples_ = samples; }
        hasSkipped_ = true;
        ++skipped_;
        return;
    }
    if (hasSkipped_) {
        hasSkipped_ = false;
        const std::size_t join = std::min(kJoinFrames, frames);
        for (std::size_t i = 0; i < join * channels_; ++i) {
            const auto in = static_cast<std::int32_t>(i / channels_);
            const auto whole = static_cast<std::int32_t>(join);
            const std::int32_t mixed = (samples[i] * in) + (skippedSamples_[i] * (whole - in));
            samples[i] = static_cast<std::int16_t>(mixed / whole);
        }
    }
    buffer_.add(samples.data(), frames);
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
