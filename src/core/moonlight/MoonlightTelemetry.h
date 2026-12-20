// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The unit translation between the satellite's wire conventions and Moonlight's,
// plus the host's motion subscription gate. One owner for both, because the two
// transports share every telemetry source: the same decoded pad report feeds a
// satellite MSG_MOTION and a Moonlight CONTROLLER_MOTION, and only the units and
// the cadence differ.
//
// Satellite (docs/contract.md): fixed-point int16, gyro at +/-2000 deg/s full
// scale, accel at +/-4 g, touch coordinates full-range int16.
// Moonlight (Wolf control.hpp): IEEE-754 floats, gyro in deg/s, accel in
// METRES PER SECOND SQUARED, touch normalised 0..1 across the pad.
//
// Forwarding the raw int16 as a float is not a rounding error, it is a
// different quantity: a gyro at rest reads 0 either way, so the mistake only
// shows up as a host seeing a pad spinning at 30000 deg/s the moment it moves.

#pragma once

#include "core/moonlight/MoonlightProtocol.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace dish::moonlight {

// Satellite int16 -> deg/s. Same unit both ends, so this is pure scale.
inline constexpr float kGyroScaleDegS = 2000.0F / 32767.0F;
// Satellite int16 -> g.
inline constexpr float kAccelScaleG = 4.0F / 32767.0F;
// ...and Moonlight wants m/s^2, so the g value is multiplied through. Leaving
// this out is a silent 9.8x under-report that a host reads as a pad lying flat
// however hard it is shaken.
inline constexpr float kStandardGravity = 9.80665F;

inline float gyroDegS(std::int16_t wire) { return static_cast<float>(wire) * kGyroScaleDegS; }

inline float accelMs2(std::int16_t wire) {
    return static_cast<float>(wire) * kAccelScaleG * kStandardGravity;
}

// Full-range int16 -> 0..1. The offset makes the minimum exactly 0 and the
// maximum exactly 1, so a finger at the pad's edge does not land at 0.5.
inline float touchNorm(std::int16_t wire) {
    return static_cast<float>(static_cast<std::int32_t>(wire) + 32768) / 65535.0F;
}

// Satellite battery status (0 unknown, 1 discharging, 2 charging, 3 full,
// 4 wired) -> Moonlight BATTERY_STATE, so the one battery publisher feeds both
// transports.
inline std::uint8_t batteryStateFromSatelliteStatus(std::uint8_t satelliteStatus) {
    switch (satelliteStatus) {
    case 1:
        return moonproto::kBatteryDischarging;
    case 2:
        return moonproto::kBatteryCharging;
    case 3:
        return moonproto::kBatteryFull;
    case 4:
        // Wired is a pad with no battery to show, powered by its cable, which
        // is what the satellite itself makes of it; charging would promise a
        // level that never comes.
        return moonproto::kBatteryNotPresent;
    default:
        return moonproto::kBatteryStateUnknown;
    }
}

// Satellite level (0..100, or 0xFF for unknown) -> Moonlight percentage. Any
// out-of-range value is reported as unknown rather than clamped: a clamp would
// show the user a confident 100% for a pad that never answered.
inline std::uint8_t batteryPercentage(std::uint8_t level) {
    return level <= 100 ? level : moonproto::kBatteryPercentageUnknown;
}

// Host-requested motion streaming for one session (MOTION_EVENT 0x5501): per
// (controller number, motion type) the requested report rate, 0 = stop.
//
// The default is OFF. A host that never subscribes gets no motion at all, which
// is the point: an unasked-for IMU stream is bandwidth the host throws away, and
// Sunshine only asks once a game has opened the sensor.
//
// Per (pad, type), not per session: one session drives up to four pads and a
// host subscribes to each independently, so a single session-wide flag would
// start every pad's stream the moment one game opened one sensor.
//
// Senders keep their own cadence -- a pad reports at whatever rate its hardware
// polls -- so shouldSend() applies the host's ceiling on top, dropping samples
// that arrive faster than asked for rather than trying to reschedule them.
//
// Lock-free and allocation-free: the control-stream receive thread writes
// subscriptions while the input threads read and pace them.
class MoonlightMotionGate {
  public:
    // rateHz 0 (or negative) unsubscribes, which is how a host says stop.
    void onMotionRequest(int controllerNumber, int reportRateHz, int motionType) {
        if (!inRange(controllerNumber, motionType)) { return; }
        Entry& entry = entries_[static_cast<std::size_t>(controllerNumber)]
                               [static_cast<std::size_t>(motionType)];
        if (reportRateHz <= 0) {
            entry.rateHz.store(0, std::memory_order_release);
            entry.lastSentUs.store(kUnset, std::memory_order_release);
            return;
        }
        entry.rateHz.store(reportRateHz, std::memory_order_release);
    }

    // Forget one pad's subscriptions (it unbound), or all of them (the session
    // ended). A returning pad must wait to be asked again rather than resuming
    // a stream the host has forgotten about.
    void clear(int controllerNumber) {
        if (controllerNumber < 0 || controllerNumber >= static_cast<int>(kMaxPads)) { return; }
        for (Entry& entry : entries_[static_cast<std::size_t>(controllerNumber)]) {
            entry.rateHz.store(0, std::memory_order_release);
            entry.lastSentUs.store(kUnset, std::memory_order_release);
        }
    }

    void clearAll() {
        for (auto& pad : entries_) {
            for (Entry& entry : pad) {
                entry.rateHz.store(0, std::memory_order_release);
                entry.lastSentUs.store(kUnset, std::memory_order_release);
            }
        }
    }

    bool wanted(int controllerNumber, int motionType) const {
        if (!inRange(controllerNumber, motionType)) { return false; }
        return entries_[static_cast<std::size_t>(controllerNumber)]
                       [static_cast<std::size_t>(motionType)]
                           .rateHz.load(std::memory_order_acquire) > 0;
    }

    // True, and marks the send, when a sample of this type is due under the
    // requested rate. `nowUs` is any monotonic microsecond clock.
    bool shouldSend(int controllerNumber, int motionType, std::int64_t nowUs) {
        if (!inRange(controllerNumber, motionType)) { return false; }
        Entry& entry = entries_[static_cast<std::size_t>(controllerNumber)]
                               [static_cast<std::size_t>(motionType)];
        const int rate = entry.rateHz.load(std::memory_order_acquire);
        if (rate <= 0) { return false; }
        const std::int64_t intervalUs = 1000000 / rate;
        std::int64_t last = entry.lastSentUs.load(std::memory_order_acquire);
        for (;;) {
            if (last != kUnset && nowUs - last < intervalUs) { return false; }
            if (entry.lastSentUs.compare_exchange_weak(last, nowUs, std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                return true;
            }
        }
    }

  private:
    static constexpr std::size_t kMaxPads = 8;
    static constexpr std::size_t kMaxMotionTypes = 4;
    static constexpr std::int64_t kUnset = std::numeric_limits<std::int64_t>::min();

    static bool inRange(int controllerNumber, int motionType) noexcept {
        return controllerNumber >= 0 && controllerNumber < static_cast<int>(kMaxPads) &&
               motionType >= 0 && motionType < static_cast<int>(kMaxMotionTypes);
    }

    struct Entry {
        std::atomic<int> rateHz{0};
        std::atomic<std::int64_t> lastSentUs{kUnset};
    };

    std::array<std::array<Entry, kMaxMotionTypes>, kMaxPads> entries_{};
};

} // namespace dish::moonlight
