// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free D-116 Wake-on-LAN state machine:
//   - 90 s total wait window (kWakeOnLanTimeoutMs)
//   - 15 s promotion from Waking -> StillWaiting ("Still waiting for the PC")
//   - 1 Hz silent/background poll cadence while waiting
//   - Monotonic attempt tokens isolating cancel-then-immediate-rewake
//   - TimedOut state at 90 s dropping any queued launch and accepting late
//     answers cleanly without auto-launching an expired queued game

#pragma once

#include "core/screen/ScreenTransientClock.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace dish::screen {

inline constexpr std::int64_t kWakeStillWaitingAfterMs = 15'000LL;
inline constexpr std::int64_t kWakePollIntervalMs = 1'000LL;

enum class WakePhase : std::uint8_t {
    Idle = 0,
    Waking = 1,
    StillWaiting = 2,
    TimedOut = 3,
};

struct WakeAppTarget {
    std::string appId;
    bool isMoonlight = false;

    bool operator==(const WakeAppTarget&) const = default;
};

struct WakeTickOutcome {
    bool shouldPoll = false;
    bool phaseChanged = false;
    bool timedOutNow = false;
    std::uint64_t attemptToken = 0ULL;
};

struct WakeOnlineOutcome {
    bool stateChanged = false;
    std::optional<WakeAppTarget> queuedApp;
};

class WakeSessionMachine {
  public:
    [[nodiscard]] WakePhase phase() const noexcept { return phase_; }
    [[nodiscard]] bool isWaiting() const noexcept {
        return phase_ == WakePhase::Waking || phase_ == WakePhase::StillWaiting;
    }
    [[nodiscard]] bool isStillWaiting() const noexcept {
        return phase_ == WakePhase::StillWaiting;
    }
    [[nodiscard]] bool isTimedOut() const noexcept { return phase_ == WakePhase::TimedOut; }
    [[nodiscard]] std::uint64_t attemptToken() const noexcept { return attemptToken_; }
    [[nodiscard]] bool isMoonlight() const noexcept { return isMoonlight_; }

    [[nodiscard]] bool matchesAttempt(std::uint64_t token) const noexcept {
        return isWaiting() && token != 0ULL && token == attemptToken_;
    }

    // Starts a fresh wake attempt; increments attemptToken monotonically so any
    // in-flight callback from a cancelled or previous attempt is isolated.
    std::uint64_t start(std::int64_t nowMs, bool isMoonlight,
                        std::optional<std::string> andPlayAppId = std::nullopt) {
        ++attemptToken_;
        phase_ = WakePhase::Waking;
        isMoonlight_ = isMoonlight;
        startedMs_ = nowMs;
        lastPollMs_ = nowMs;
        if (andPlayAppId.has_value() && !andPlayAppId->empty()) {
            queuedApp_ = WakeAppTarget{std::move(*andPlayAppId), isMoonlight};
        } else {
            queuedApp_.reset();
        }
        return attemptToken_;
    }

    // Cancels active waiting or dismisses a TimedOut notice, dropping any queued
    // launch and bumping attemptToken so stale replies cannot leak into a re-wake.
    bool cancel() {
        if (phase_ == WakePhase::Idle) { return false; }
        ++attemptToken_;
        phase_ = WakePhase::Idle;
        startedMs_ = 0;
        lastPollMs_ = 0;
        queuedApp_.reset();
        return true;
    }

    // Advances monotonic time: promotes Waking -> StillWaiting at 15 s, triggers
    // 1 Hz background polling while waiting, and expires to TimedOut at 90 s.
    [[nodiscard]] WakeTickOutcome tick(std::int64_t nowMs) {
        WakeTickOutcome out{};
        out.attemptToken = attemptToken_;
        if (!isWaiting()) { return out; }

        const std::int64_t elapsed = nowMs - startedMs_;
        if (elapsed >= kWakeOnLanTimeoutMs) {
            phase_ = WakePhase::TimedOut;
            queuedApp_.reset();
            out.phaseChanged = true;
            out.timedOutNow = true;
            return out;
        }
        if (phase_ == WakePhase::Waking && elapsed >= kWakeStillWaitingAfterMs) {
            phase_ = WakePhase::StillWaiting;
            out.phaseChanged = true;
        }
        if ((nowMs - lastPollMs_) >= kWakePollIntervalMs) {
            lastPollMs_ = nowMs;
            out.shouldPoll = true;
        }
        return out;
    }

    // Handles the PC becoming reachable/live:
    // - While waiting (Waking/StillWaiting): settles to Idle and returns any
    //   queued app target so the caller launches it.
    // - While TimedOut (late answer > 90 s): clears TimedOut to Idle and returns
    //   std::nullopt so an expired queued app never auto-launches unexpectedly.
    [[nodiscard]] WakeOnlineOutcome onPcOnline() {
        WakeOnlineOutcome out{};
        if (phase_ == WakePhase::Idle) { return out; }
        const bool wasWaiting = isWaiting();
        phase_ = WakePhase::Idle;
        startedMs_ = 0;
        lastPollMs_ = 0;
        if (wasWaiting && queuedApp_.has_value()) { out.queuedApp = std::move(queuedApp_); }
        queuedApp_.reset();
        out.stateChanged = true;
        return out;
    }

  private:
    WakePhase phase_ = WakePhase::Idle;
    bool isMoonlight_ = false;
    std::uint64_t attemptToken_ = 0ULL;
    std::int64_t startedMs_ = 0;
    std::int64_t lastPollMs_ = 0;
    std::optional<WakeAppTarget> queuedApp_;
};

} // namespace dish::screen
