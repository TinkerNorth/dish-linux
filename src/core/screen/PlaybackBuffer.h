// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free 48 kHz multi-channel (2.0 / 5.1 / 7.1) PCM playback buffer between
// SoundDecoder and the real-time PipeWire / SDL2 audio callback (ScreenAudio
// thread), with a continuous PI-controlled fractional clock-drift resampler
// (rate clamped to [0.995, 1.005], targeting 8-10 ms steady-state cushion),
// whole-frame overflow rejection (preventing 5.1 channel rotation), click-free
// 1:1 <-> resample transitions, and smooth deadband re-entry.
// Zero locks, zero heap allocations, zero blocking.

#pragma once

#include "core/screen/BulkSpscRing.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

inline constexpr std::uint32_t kSoundRateHz = 48000U;
inline constexpr std::size_t kSoundChannels = 2;
inline constexpr std::size_t kMaxSoundChannels = 8;
inline constexpr std::size_t kSoundPacketFrames = 240; // 5 ms at 48 kHz

constexpr std::size_t clampSoundChannels(std::size_t channels) noexcept {
    if (channels == 6U) { return 6U; }
    if (channels == 8U) { return 8U; }
    return 2U;
}

class PlaybackBuffer {
  public:
    // Target 9-10 ms steady-state cushion (432-480 frames at 48 kHz) per D-101.
    static constexpr std::uint32_t kTargetDepthFrames = 432U; // 9 ms
    static constexpr std::uint32_t kMinDepthFrames =
        static_cast<std::uint32_t>(kSoundPacketFrames * 2U); // 10 ms
    static constexpr std::uint32_t kMaxDepthFrames =
        static_cast<std::uint32_t>(kSoundPacketFrames * 5U); // 25 ms

    static constexpr double kMinResampleRatio = 0.995;
    static constexpr double kMaxResampleRatio = 1.005;

    explicit PlaybackBuffer(std::size_t channels = kSoundChannels) noexcept
        : channels_(clampSoundChannels(channels)) {}

    std::size_t channels() const noexcept { return channels_; }

    // Call only while the audio callback is stopped.
    void setChannels(std::size_t channels) noexcept {
        channels_ = clampSoundChannels(channels);
        clear();
    }

    // Audio callback side (ThreadRole::ScreenAudio): fills `frames` interleaved
    // int16 frames with PI-controlled fractional drift compensation, padding
    // with silence on underrun or prefill. Never waits, never allocates.
    void play(std::int16_t* out, std::size_t frames) noexcept {
        if (out == nullptr || frames == 0U) { return; }
        if (frames > mostAsked_.load(std::memory_order_relaxed)) {
            mostAsked_.store(static_cast<std::uint32_t>(frames), std::memory_order_relaxed);
        }
        const std::size_t ch = channels_;
        const std::size_t waiting = samples_.depth() / ch;
        const std::uint32_t depth = wantedFrames();
        if (filling_ && waiting < std::max<std::size_t>(depth, frames) && waited_ < depth) {
            waited_ = waiting == 0U ? 0U : (waited_ + static_cast<std::uint32_t>(frames));
            std::fill_n(out, frames * ch, std::int16_t{0});
            return;
        }
        filling_ = false;
        waited_ = 0U;

        // Update PI drift servo gently against target fill level.
        const double errorFrames =
            static_cast<double>(waiting) - static_cast<double>(std::max(depth, kTargetDepthFrames));
        const bool inDeadband = std::abs(errorFrames) <= 48.0;
        bool settlingToFastPath = false;
        if (inDeadband) {
            // Decay integral inside deadband so locked clocks return smoothly
            // to exact 1.0x pass-through without lingering offset.
            piIntegral_ *= 0.92;
            if (std::abs(piIntegral_) < 1e-5) { piIntegral_ = 0.0; }
            if (piIntegral_ == 0.0) {
                if (fracPos_ == 0.0 && !hasNextFrame_) {
                    driftRatio_ = 1.0;
                } else {
                    // Gently advance phase toward the next integer frame
                    // boundary (1.0) so we re-enter 1:1 bulk pop seamlessly.
                    driftRatio_ = 1.002;
                    settlingToFastPath = true;
                }
            } else {
                driftRatio_ = std::clamp(1.0 + piIntegral_, kMinResampleRatio, kMaxResampleRatio);
            }
        } else {
            constexpr double kKp = 0.000004;
            constexpr double kKi = 0.00000015;
            piIntegral_ = std::clamp(piIntegral_ + (errorFrames * kKi), -0.004, 0.004);
            driftRatio_ = std::clamp(1.0 + (errorFrames * kKp) + piIntegral_, kMinResampleRatio,
                                     kMaxResampleRatio);
        }
        ratioPermille_.store(static_cast<std::uint32_t>(std::nearbyint(driftRatio_ * 1000.0)),
                             std::memory_order_relaxed);

        // Exact 1:1 fast path when clock drift is within deadband and phase is aligned.
        if (driftRatio_ == 1.0 && fracPos_ == 0.0 && !hasNextFrame_) {
            const std::size_t neededSamples = frames * ch;
            const std::size_t got = samples_.pop(out, neededSamples);
            if (got >= ch) {
                const std::size_t lastFrameOff = got - ch;
                for (std::size_t c = 0U; c < ch; ++c) { prevFrame_[c] = out[lastFrameOff + c]; }
                hasPrevFrame_ = true;
            }
            wasFastPath_ = true;
            if (got == neededSamples) { return; }
            std::fill_n(out + got, neededSamples - got, std::int16_t{0});
            filling_ = true;
            fracPos_ = 0.0;
            hasNextFrame_ = false;
            wasFastPath_ = false;
            ranDry_.fetch_add(1U, std::memory_order_release);
            return;
        }

        // Entering fractional interpolation from 1:1 fast path: prevFrame_ holds
        // the last emitted sample, so advance initial phase by driftRatio_ to
        // avoid duplicating prevFrame_ (eliminates 1-sample transition click).
        if (wasFastPath_ && hasPrevFrame_ && !hasNextFrame_) {
            fracPos_ = driftRatio_;
            wasFastPath_ = false;
        }

        if (!hasPrevFrame_) {
            if (samples_.pop(prevFrame_.data(), ch) != ch) {
                std::fill_n(out, frames * ch, std::int16_t{0});
                filling_ = true;
                ranDry_.fetch_add(1U, std::memory_order_release);
                return;
            }
            hasPrevFrame_ = true;
            fracPos_ = 0.0;
        }
        if (!hasNextFrame_) {
            if (samples_.pop(nextFrame_.data(), ch) != ch) {
                std::fill_n(out, frames * ch, std::int16_t{0});
                filling_ = true;
                ranDry_.fetch_add(1U, std::memory_order_release);
                return;
            }
            hasNextFrame_ = true;
        }

        for (std::size_t f = 0U; f < frames; ++f) {
            while (fracPos_ >= 1.0) {
                prevFrame_ = nextFrame_;
                fracPos_ -= 1.0;
                if (settlingToFastPath && fracPos_ < 0.01) {
                    // Phase reached the integer boundary; emit prevFrame_ now
                    // and switch cleanly to bulk 1:1 pop for the rest of out.
                    for (std::size_t c = 0U; c < ch; ++c) { out[(f * ch) + c] = prevFrame_[c]; }
                    hasNextFrame_ = false;
                    fracPos_ = 0.0;
                    driftRatio_ = 1.0;
                    ratioPermille_.store(1000U, std::memory_order_relaxed);
                    wasFastPath_ = true;
                    const std::size_t remFrames = frames - (f + 1U);
                    if (remFrames > 0U) {
                        const std::size_t remSamples = remFrames * ch;
                        std::int16_t* remOut = out + ((f + 1U) * ch);
                        const std::size_t got = samples_.pop(remOut, remSamples);
                        if (got >= ch) {
                            const std::size_t lastOff = got - ch;
                            for (std::size_t c = 0U; c < ch; ++c) {
                                prevFrame_[c] = remOut[lastOff + c];
                            }
                        }
                        if (got < remSamples) {
                            std::fill_n(remOut + got, remSamples - got, std::int16_t{0});
                            filling_ = true;
                            wasFastPath_ = false;
                            ranDry_.fetch_add(1U, std::memory_order_release);
                        }
                    }
                    return;
                }
                if (samples_.pop(nextFrame_.data(), ch) != ch) {
                    std::fill_n(out + (f * ch), (frames - f) * ch, std::int16_t{0});
                    filling_ = true;
                    fracPos_ = 0.0;
                    hasNextFrame_ = false;
                    wasFastPath_ = false;
                    ranDry_.fetch_add(1U, std::memory_order_release);
                    return;
                }
            }
            const auto alpha = static_cast<float>(fracPos_);
            const float oneMinus = 1.0F - alpha;
            for (std::size_t c = 0U; c < ch; ++c) {
                const float s = (static_cast<float>(prevFrame_[c]) * oneMinus) +
                                (static_cast<float>(nextFrame_[c]) * alpha);
                const int rounded = static_cast<int>(s >= 0.0F ? (s + 0.5F) : (s - 0.5F));
                out[(f * ch) + c] = static_cast<std::int16_t>(std::clamp(rounded, -32768, 32767));
            }
            fracPos_ += driftRatio_;
        }
    }

    // Decoder side: appends `frames` interleaved int16 frames atomically as
    // whole frames. Drops the entire chunk if free space is insufficient so
    // multi-channel streams (5.1: 6 channels does not divide 65536) can NEVER
    // partially write and rotate channel alignment.
    bool add(const std::int16_t* samples, std::size_t frames) noexcept {
        if (samples == nullptr || frames == 0U) { return false; }
        const std::size_t needed = frames * channels_;
        if (samples_.freeSpace() < needed) { return false; }
        return samples_.push(samples, needed) == needed;
    }

    std::size_t waitingFrames() const noexcept { return samples_.depth() / channels_; }
    std::uint32_t wantedFrames() const noexcept { return wanted_.load(std::memory_order_relaxed); }
    void want(std::uint32_t frames) noexcept { wanted_.store(frames, std::memory_order_relaxed); }
    std::uint32_t mostAskedFrames() const noexcept {
        return mostAsked_.load(std::memory_order_relaxed);
    }
    std::uint32_t timesDry() const noexcept { return ranDry_.load(std::memory_order_acquire); }
    double currentDriftRatio() const noexcept {
        return static_cast<double>(ratioPermille_.load(std::memory_order_relaxed)) / 1000.0;
    }
    bool isFastPathAligned() const noexcept {
        return driftRatio_ == 1.0 && fracPos_ == 0.0 && !hasNextFrame_;
    }

    // Call only while the audio callback is stopped.
    void clear() noexcept {
        std::array<std::int16_t, kSoundPacketFrames * kMaxSoundChannels> scrap{};
        while (samples_.pop(scrap.data(), scrap.size()) != 0U) {}
        filling_ = true;
        waited_ = 0U;
        driftRatio_ = 1.0;
        piIntegral_ = 0.0;
        fracPos_ = 0.0;
        hasPrevFrame_ = false;
        hasNextFrame_ = false;
        wasFastPath_ = false;
        prevFrame_.fill(0);
        nextFrame_.fill(0);
        ratioPermille_.store(1000U, std::memory_order_relaxed);
    }

  private:
    static constexpr std::size_t kSamples = 65536; // ~170 ms at 8 ch, ~680 ms at 2 ch

    std::size_t channels_ = kSoundChannels;
    BulkSpscRing<std::int16_t, kSamples> samples_;
    std::atomic<std::uint32_t> wanted_{kMinDepthFrames};
    std::atomic<std::uint32_t> ranDry_{0U};
    std::atomic<std::uint32_t> mostAsked_{0U};
    std::atomic<std::uint32_t> ratioPermille_{1000U};
    bool filling_ = true;
    std::uint32_t waited_ = 0U;
    double driftRatio_ = 1.0;
    double piIntegral_ = 0.0;
    double fracPos_ = 0.0;
    bool hasPrevFrame_ = false;
    bool hasNextFrame_ = false;
    bool wasFastPath_ = false;
    std::array<std::int16_t, kMaxSoundChannels> prevFrame_{};
    std::array<std::int16_t, kMaxSoundChannels> nextFrame_{};
};

} // namespace dish::screen
