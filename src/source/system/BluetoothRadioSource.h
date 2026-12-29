// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns BlueZ D-Bus radio state subscription and coalesced async probes so
// src/qml/ never touches QDBusConnection::systemBus().

#pragma once

#include "source/system/BluetoothRadioProbe.h"

#include <QObject>

namespace dish::source::system {

class IBluetoothRadioSource : public QObject {
    Q_OBJECT

  public:
    explicit IBluetoothRadioSource(QObject* parent = nullptr) : QObject(parent) {}
    ~IBluetoothRadioSource() override = default;

    virtual bool present() const noexcept = 0;
    virtual bool enabled() const noexcept = 0;
    virtual void refresh() = 0;

  Q_SIGNALS:
    void stateChanged();
};

class BluezRadioSource final : public IBluetoothRadioSource {
    Q_OBJECT

  public:
    explicit BluezRadioSource(QObject* parent = nullptr);
    ~BluezRadioSource() override = default;

    BluezRadioSource(const BluezRadioSource&) = delete;
    BluezRadioSource& operator=(const BluezRadioSource&) = delete;

    bool present() const noexcept override { return present_; }
    bool enabled() const noexcept override { return enabled_; }
    void refresh() override;

  private Q_SLOTS:
    void onBluezRadioEvent();

  private:
    bool present_ = false;
    bool enabled_ = false;
    bool probeInFlight_ = false;
    bool probePending_ = false;
};

} // namespace dish::source::system
