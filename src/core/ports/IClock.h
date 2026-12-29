// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical Qt-free clock and deterministic timer-scheduler ports for
// dish_pure_core and dish_composer (zero QTimer wall-clock polling in tests).

#pragma once

#include <chrono>
#include <cstdint>
#include <functional>

namespace dish::ports {

class IClock {
  public:
    virtual ~IClock() = default;

    [[nodiscard]] virtual std::int64_t nowMs() const noexcept = 0;
    [[nodiscard]] virtual std::int64_t nowUs() const noexcept = 0;
};

class SteadyClock final : public IClock {
  public:
    [[nodiscard]] std::int64_t nowMs() const noexcept override {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    [[nodiscard]] std::int64_t nowUs() const noexcept override {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
};

struct TimerHandle {
    std::uint64_t id = 0ULL;
    [[nodiscard]] constexpr bool valid() const noexcept { return id != 0ULL; }
    constexpr bool operator==(const TimerHandle&) const noexcept = default;
};

class ITimerScheduler {
  public:
    virtual ~ITimerScheduler() = default;

    virtual TimerHandle scheduleOnce(std::int64_t delayMs, std::function<void()> fn) = 0;
    virtual TimerHandle scheduleRepeating(std::int64_t periodMs, std::function<void()> fn) = 0;
    virtual void cancel(TimerHandle handle) = 0;
};

} // namespace dish::ports
