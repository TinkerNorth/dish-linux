// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/input/PumpPacing.h"

#include <QObject>
#include <QSet>
#include <QSettings>
#include <QString>

#include <atomic>
#include <cstdint>
#include <memory>

namespace dish {

// There is no custom-colour picker: a forwarder reflects what the host game sets,
// so the only meaningful axis is follow versus off.
enum class LightbarMode : std::uint8_t {
    FollowGame, // apply the colour the host game writes, via MSG_LIGHTBAR
    Off,        // leave the controller's light bar untouched
};

// `lightbarModeFromKey` is lenient: an unknown or empty key falls back to
// FollowGame.
QString lightbarModeToKey(LightbarMode mode);
LightbarMode lightbarModeFromKey(const QString& key);
QString lightbarModeLabel(LightbarMode mode);

// User-facing global switches for Settings › Forwarded features (D-4, D-72),
// persisted to QSettings: Motion, Rumble, Touchpad, and Light bar.
//
// Setters are main-thread only (they touch QSettings and emit changed()).
// All four boolean readers read relaxed std::atomic<bool> mirrors so hot input
// and receive threads never take a lock or touch the QObject / QSettings.
class FeatureSettings : public QObject {
    Q_OBJECT
  public:
    explicit FeatureSettings(QObject* parent = nullptr);
    // Test seam: inject an in-memory or temp-file store.
    explicit FeatureSettings(std::unique_ptr<QSettings> settings, QObject* parent = nullptr);
    ~FeatureSettings() override;

    LightbarMode lightbarMode() const { return lightbarMode_; }
    void setLightbarMode(LightbarMode mode);

    bool lightbarFollowGame() const { return lightbarFollowGame_.load(std::memory_order_relaxed); }

    // Per-controller light-bar override (D-88). Defaults to true (FollowGame);
    // combined with global lightbarFollowGame() in SlotRouter::liveRoute() +
    // lock-free hot receive paths. Main-thread only.
    bool slotLightbarFollowGame(const QString& slotId) const;
    void setSlotLightbarFollowGame(const QString& slotId, bool followGame);
    void forgetSlotLightbar(const QString& slotId);
    void carrySlotLightbar(const QString& fromSlotId, const QString& toSlotId);

    bool motionEnabled() const { return motionEnabledAtomic_.load(std::memory_order_relaxed); }
    void setMotionEnabled(bool enabled);

    bool rumbleEnabled() const { return rumbleEnabledAtomic_.load(std::memory_order_relaxed); }
    void setRumbleEnabled(bool enabled);

    bool touchpadEnabled() const { return touchpadEnabledAtomic_.load(std::memory_order_relaxed); }
    void setTouchpadEnabled(bool enabled);

    // How the SDL thread paces its pump, from input/pumpSpin and input/pumpPeriodUs as they were
    // when this object loaded. Neither key is in the GUI; both are an experiment.
    input::pump::PumpPolicy pumpPolicy() const { return pumpPolicy_; }

  signals:
    void changed();

  private:
    void load();
    void saveSlotLightbarOverrides();

    std::unique_ptr<QSettings> settings_;
    LightbarMode lightbarMode_ = LightbarMode::FollowGame;
    QSet<QString> lightbarDisabledSlots_;
    bool motionEnabled_ = true;
    bool rumbleEnabled_ = true;
    bool touchpadEnabled_ = true;
    // Lock-free atomic mirrors for input/receive hot threads (test_lock_laws).
    std::atomic<bool> lightbarFollowGame_{true};
    std::atomic<bool> motionEnabledAtomic_{true};
    std::atomic<bool> rumbleEnabledAtomic_{true};
    std::atomic<bool> touchpadEnabledAtomic_{true};
    input::pump::PumpPolicy pumpPolicy_{};
};

} // namespace dish
