// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure deadline math for screen/sound transient states (8 s close-app timeout,
// 4 s transient pill notices, 10-minute local ending expiry). Zero Qt!

#pragma once

#include "core/screen/ScreenDecisions.h"

#include <cstdint>

namespace dish::screen {

inline constexpr std::int64_t kLocalEndingExpiryMs = 10LL * 60LL * 1000LL;
// Shared D-116 Wake-on-LAN wait window across all Dish clients (90 s, cancellable).
inline constexpr std::int64_t kWakeOnLanTimeoutMs = 90'000LL;
inline constexpr std::int64_t kSleepResumeTimeoutMs = 12'000LL;

struct ScreenTransientTimers {
    bool closingActive = false;
    std::int64_t closingStartedMs = 0;
    std::int64_t stillRunningUntilMs = 0;
    std::int64_t soundFailedUntilMs = 0;
    std::int64_t soundOffUntilMs = 0;
    PlayEndKind localPictureEnd = PlayEndKind::None;
    std::int64_t localEndingSinceMs = 0;
};

struct ScreenTransientTickOutcome {
    bool closingTimedOut = false;
    bool stillRunningExpired = false;
    bool soundFailedExpired = false;
    bool soundOffExpired = false;
    bool localEndingExpired = false;

    [[nodiscard]] constexpr bool anyChanged() const noexcept {
        return closingTimedOut || stillRunningExpired || soundFailedExpired || soundOffExpired ||
               localEndingExpired;
    }
};

[[nodiscard]] constexpr ScreenTransientTickOutcome
evaluateScreenTransientTimers(const ScreenTransientTimers& timers, std::int64_t nowMs) noexcept {
    ScreenTransientTickOutcome out{};
    if (timers.closingActive &&
        (nowMs - timers.closingStartedMs) >= kCloseAppStillRunningTimeoutMs) {
        out.closingTimedOut = true;
    }
    if (timers.stillRunningUntilMs > 0 && nowMs >= timers.stillRunningUntilMs) {
        out.stillRunningExpired = true;
    }
    if (timers.soundFailedUntilMs > 0 && nowMs >= timers.soundFailedUntilMs) {
        out.soundFailedExpired = true;
    }
    if (timers.soundOffUntilMs > 0 && nowMs >= timers.soundOffUntilMs) {
        out.soundOffExpired = true;
    }
    if (timers.localPictureEnd != PlayEndKind::None &&
        (nowMs - timers.localEndingSinceMs) >= kLocalEndingExpiryMs) {
        out.localEndingExpired = true;
    }
    return out;
}

[[nodiscard]] constexpr bool isTransientActive(std::int64_t untilMs, std::int64_t nowMs) noexcept {
    return untilMs > 0 && nowMs < untilMs;
}

} // namespace dish::screen
