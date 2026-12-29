// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Turns logind's suspend edge into connection commands. The effect sink is a
// seam so the reduction can be pinned without a bus or a live satellite.

#pragma once

#include "core/reducer/SleepCycle.h"

#include <QObject>

#include <functional>

namespace dish::source {
class SleepMonitor;
} // namespace dish::source

namespace dish::composer {

class ConnectionCoordinator;
class PowerLifecycleBridge;

class SleepCoordinator : public QObject {
    Q_OBJECT
  public:
    using EffectSink = std::function<void(reducer::SleepEffect)>;

    SleepCoordinator(source::SleepMonitor* monitor, ConnectionCoordinator* connections,
                     PowerLifecycleBridge* powerBridge = nullptr, QObject* parent = nullptr);
    SleepCoordinator(source::SleepMonitor* monitor, EffectSink sink, QObject* parent = nullptr);
    ~SleepCoordinator() override = default;

    void setPowerBridge(PowerLifecycleBridge* powerBridge) noexcept { powerBridge_ = powerBridge; }

    reducer::SleepPhase phase() const { return phase_; }

  signals:
    void sleepStateChanged(bool sleeping);

  private:
    void onPreparingForSleep(bool starting);

    EffectSink sink_;
    PowerLifecycleBridge* powerBridge_ = nullptr;
    reducer::SleepPhase phase_ = reducer::SleepPhase::Awake;
};

} // namespace dish::composer
