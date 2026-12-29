// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The update checker's lifecycle FSM. Pure Qt-free C++20.

#pragma once

#include "core/update/UpdateManifest.h"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace dish::reducer {

enum class UpdatePhase : std::uint8_t {
    Disabled,  // checks turned off: no timers, no QNAM, no network IO at all
    Idle,      // enabled, nothing known yet
    Checking,  // a manifest fetch is in flight
    UpToDate,  // the newest published release is this one (or a skipped one)
    Available, // newer exists; the UI links to it
    Failed,    // the last attempt failed; `error` says how
};

enum class UpdateError : std::uint8_t {
    None,
    Offline,         // reachability gate; no request was made
    Http,            // transport, TLS, status code
    ManifestInvalid, // any manifest parse rejection, incl. portal HTML
};

enum class UpdateNotice : std::uint8_t { Available, Unsupported };

enum class UpdateTrigger : std::uint8_t { Startup, Periodic, Manual, Retry };

struct UpdateStatus {
    UpdatePhase phase = UpdatePhase::Idle;
    std::string currentVersion; // DISH_VERSION, seeded once by the checker
    std::string availableVersion;
    std::string notesUrl;
    std::string minimumSupportedVersion;

    int consecutiveFailures = 0;
    UpdateError error = UpdateError::None;

    bool checksEnabled = true;
    bool required = false; // currentVersion < minimumSupportedVersion

    std::string skippedVersion;
    bool online = true;

    bool operator==(const UpdateStatus& o) const {
        return phase == o.phase && currentVersion == o.currentVersion &&
               availableVersion == o.availableVersion && notesUrl == o.notesUrl &&
               minimumSupportedVersion == o.minimumSupportedVersion &&
               consecutiveFailures == o.consecutiveFailures && error == o.error &&
               checksEnabled == o.checksEnabled && required == o.required &&
               skippedVersion == o.skippedVersion && online == o.online;
    }
    bool operator!=(const UpdateStatus& o) const { return !(*this == o); }
};

namespace update_schedule {

inline constexpr int kStartupDelayMs = 15'000;
inline constexpr std::int64_t kMinCheckGapMs = 60LL * 60 * 1000;           // 1 h
inline constexpr std::int64_t kFutureSkewEscapeMs = 24LL * 60 * 60 * 1000; // 24 h
inline constexpr int kPeriodicIntervalMs = 4 * 60 * 60 * 1000;             // 4 h
inline constexpr int kBackoffBaseMs = 10 * 60 * 1000;                      // 10 min
inline constexpr int kBackoffCapMs = 6 * 60 * 60 * 1000;                   // 6 h
inline constexpr double kBackoffJitter = 0.2;                              // +-20 percent
inline constexpr int kManualMinGapMs = 10'000;                             // manual rate limit
inline constexpr int kReconnectCheckDelayMs = 30'000;                      // after Online returns

constexpr int backoffDelayMs(int failures) {
    if (failures <= 1) { return kBackoffBaseMs; }
    long long delay = kBackoffBaseMs;
    for (int i = 1; i < failures; ++i) {
        delay *= 2;
        if (delay >= kBackoffCapMs) { return kBackoffCapMs; }
    }
    return static_cast<int>(delay);
}

constexpr int jitteredDelayMs(int baseMs, double unit) {
    const double clamped = unit < 0.0 ? 0.0 : (unit > 1.0 ? 1.0 : unit);
    const double factor = 1.0 - kBackoffJitter + (2.0 * kBackoffJitter * clamped);
    const double scaled = static_cast<double>(baseMs) * factor;
    return scaled < 0.0 ? 0 : static_cast<int>(scaled);
}

} // namespace update_schedule

namespace update_event {

struct PrefsChanged {
    bool checksEnabled = true;
    std::string skippedVersion;
    bool operator==(const PrefsChanged& o) const {
        return checksEnabled == o.checksEnabled && skippedVersion == o.skippedVersion;
    }
};
struct CheckRequested {
    UpdateTrigger trigger = UpdateTrigger::Periodic;
    bool operator==(const CheckRequested& o) const { return trigger == o.trigger; }
};
struct ManifestArrived {
    dish::update::UpdateManifest manifest;
    bool operator==(const ManifestArrived& o) const { return manifest == o.manifest; }
};
struct CheckFailed {
    UpdateError error = UpdateError::Http;
    bool operator==(const CheckFailed& o) const { return error == o.error; }
};
struct SkipRequested {
    std::string version;
    bool operator==(const SkipRequested& o) const { return version == o.version; }
};
struct ReachabilityChanged {
    bool online = true;
    bool operator==(const ReachabilityChanged& o) const { return online == o.online; }
};

} // namespace update_event

using UpdateEvent = std::variant<update_event::PrefsChanged, update_event::CheckRequested,
                                 update_event::ManifestArrived, update_event::CheckFailed,
                                 update_event::SkipRequested, update_event::ReachabilityChanged>;

namespace update_effect {

struct FetchManifest {
    bool manual = false;
    bool operator==(const FetchManifest& o) const { return manual == o.manual; }
};
struct ScheduleNextCheck {
    int delayMs = 0;
    bool operator==(const ScheduleNextCheck& o) const { return delayMs == o.delayMs; }
};
struct PersistLastCheck {
    bool operator==(const PersistLastCheck&) const { return true; }
};
struct Notify {
    UpdateNotice notice = UpdateNotice::Available;
    std::string version;
    bool operator==(const Notify& o) const { return notice == o.notice && version == o.version; }
};

} // namespace update_effect

using UpdateEffect = std::variant<update_effect::FetchManifest, update_effect::ScheduleNextCheck,
                                  update_effect::PersistLastCheck, update_effect::Notify>;

struct UpdateReduction {
    UpdateStatus next;
    std::vector<UpdateEffect> effects;
};

UpdateReduction reduceUpdate(const UpdateStatus& s, const UpdateEvent& event);

} // namespace dish::reducer
