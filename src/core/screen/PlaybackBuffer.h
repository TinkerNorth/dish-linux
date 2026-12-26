// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free 48 kHz stereo PCM playback buffer between SoundDecoder and the
// real-time PipeWire / SDL2 audio callback (ScreenAudio thread). Zero locks,
// zero heap allocations, zero blocking.

#pragma once

#include "core/screen/BulkSpscRing.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

inline constexpr std::uint32_t kSoundRateHz = 48000U;
inline constexpr std::size_t kSoundChannels = 2;
inline constexpr std::size_t kSoundPacketFrames = 240; // 5 ms at 48 kHz

class PlaybackBuffer {
  public:
    static constexpr std::uint32_t kMinDepthFrames =
        static_cast<std::uint32_t>(kSoundPacketFrames * 3); // 15 ms
    static constexpr std::uint32_t kMaxDepthFrames =
        static_cast<std::uint32_t>(kSoundPacketFrames * 5); // 25 ms

    // Audio callback side (ThreadRole::ScreenAudio): fills `frames` stereo
    // int16 frames, padding with silence on underrun or prefill. Never waits.
    void play(std::int16_t* out, std::size_t frames) noexcept {
        if (frames > mostAsked_.load(std::memory_order_relaxed)) {
            mostAsked_.store(static_cast<std::uint32_t>(frames), std::memory_order_relaxed);
        }
        const std::size_t waiting = samples_.depth() / kSoundChannels;
        const std::uint32_t depth = wantedFrames();
        if (filling_ && waiting < std::max<std::size_t>(depth, frames) && waited_ < depth) {
            waited_ = waiting == 0U ? 0U : (waited_ + static_cast<std::uint32_t>(frames));
            std::fill_n(out, frames * kSoundChannels, std::int16_t{0});
            return;
        }
        filling_ = false;
        waited_ = 0U;
        const std::size_t neededSamples = frames * kSoundChannels;
        const std::size_t got = samples_.pop(out, neededSamples);
        if (got == neededSamples) { return; }
        std::fill_n(out + got, neededSamples - got, std::int16_t{0});
        filling_ = true;
        ranDry_.fetch_add(1U, std::memory_order_release);
    }

    // Decoder side: appends `frames` stereo int16 frames.
    void add(const std::int16_t* samples, std::size_t frames) noexcept {
        samples_.push(samples, frames * kSoundChannels);
    }

    std::size_t waitingFrames() const noexcept { return samples_.depth() / kSoundChannels; }
    std::uint32_t wantedFrames() const noexcept { return wanted_.load(std::memory_order_relaxed); }
    void want(std::uint32_t frames) noexcept { wanted_.store(frames, std::memory_order_relaxed); }
    std::uint32_t mostAskedFrames() const noexcept {
        return mostAsked_.load(std::memory_order_relaxed);
    }
    std::uint32_t timesDry() const noexcept { return ranDry_.load(std::memory_order_acquire); }

    // Call only while the audio callback is stopped.
    void clear() noexcept {
        std::array<std::int16_t, kSoundPacketFrames * kSoundChannels> scrap{};
        while (samples_.pop(scrap.data(), scrap.size()) != 0U) {}
        filling_ = true;
        waited_ = 0U;
    }

  private:
    static constexpr std::size_t kSamples = 16384; // ~170 ms of stereo

    BulkSpscRing<std::int16_t, kSamples> samples_;
    std::atomic<std::uint32_t> wanted_{kMinDepthFrames};
    std::atomic<std::uint32_t> ranDry_{0U};
    std::atomic<std::uint32_t> mostAsked_{0U};
    bool filling_ = true;
    std::uint32_t waited_ = 0U;
};

} // namespace dish::screen
