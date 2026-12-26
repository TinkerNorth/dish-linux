// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Monotonic stream clock and minimum-RTT clock offset tracker for estimating
// capture-to-display latency across host and client clocks.

#pragma once

#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

class StreamClock {
  public:
    StreamClock() noexcept : start_(std::chrono::steady_clock::now()) {}

    std::uint64_t nowUs() const noexcept {
        const auto passed = std::chrono::steady_clock::now() - start_;
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(passed).count();
        return us > 0 ? static_cast<std::uint64_t>(us) : 0U;
    }

  private:
    std::chrono::steady_clock::time_point start_;
};

class ClockOffset {
  public:
    void take(const PongMessage& pong, std::uint64_t nowUs) noexcept {
        if (pong.clientTimeUs > nowUs || pong.hostSendUs < pong.hostReceiveUs) { return; }
        const std::uint64_t held = pong.hostSendUs - pong.hostReceiveUs;
        const std::uint64_t away = nowUs - pong.clientTimeUs;
        if (held > away) { return; }
        latestRoundTripUs_ = away - held;
        const std::uint64_t offset =
            (pong.hostReceiveUs + (held / 2U)) - (pong.clientTimeUs + (away / 2U));
        kept_[count_ % kKept] = Exchange{latestRoundTripUs_, offset};
        ++count_;
    }

    bool isKnown() const noexcept { return count_ != 0U; }
    std::uint64_t latestRoundTripUs() const noexcept { return latestRoundTripUs_; }

    std::uint32_t onHost(std::uint64_t localUs) const noexcept {
        const std::size_t used = std::min(count_, kKept);
        const Exchange* best = &kept_[0];
        for (std::size_t i = 1; i < used; ++i) {
            if (kept_[i].roundTripUs < best->roundTripUs) { best = &kept_[i]; }
        }
        return static_cast<std::uint32_t>((localUs + best->offset) & 0xFFFFFFFFULL);
    }

  private:
    static constexpr std::size_t kKept = 16;

    struct Exchange {
        std::uint64_t roundTripUs = 0U;
        std::uint64_t offset = 0U;
    };

    std::array<Exchange, kKept> kept_{};
    std::size_t count_ = 0;
    std::uint64_t latestRoundTripUs_ = 0U;
};

} // namespace dish::screen
