// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/BluetoothRadioSource.h"

#include <QDBusConnection>
#include <QPointer>
#include <QStringList>

namespace dish::source::system {

BluezRadioSource::BluezRadioSource(QObject* parent)
    : IBluetoothRadioSource(parent), present_(source::bluetoothSysfsPresent()) {
    QDBusConnection systemBus = QDBusConnection::systemBus();
    if (systemBus.isConnected()) {
        systemBus.connect(QStringLiteral("org.bluez"), QString(),
                          QStringLiteral("org.freedesktop.DBus.Properties"),
                          QStringLiteral("PropertiesChanged"),
                          QStringList{QStringLiteral("org.bluez.Adapter1")}, QString(), this,
                          SLOT(onBluezRadioEvent()));
        systemBus.connect(QStringLiteral("org.bluez"), QStringLiteral("/"),
                          QStringLiteral("org.freedesktop.DBus.ObjectManager"),
                          QStringLiteral("InterfacesAdded"), this, SLOT(onBluezRadioEvent()));
        systemBus.connect(QStringLiteral("org.bluez"), QStringLiteral("/"),
                          QStringLiteral("org.freedesktop.DBus.ObjectManager"),
                          QStringLiteral("InterfacesRemoved"), this, SLOT(onBluezRadioEvent()));
    }
    refresh();
}

void BluezRadioSource::onBluezRadioEvent() { refresh(); }

void BluezRadioSource::refresh() {
    if (probeInFlight_) {
        probePending_ = true;
        return;
    }
    probeInFlight_ = true;
    const QPointer<BluezRadioSource> self(this);
    source::probeBluetoothRadioAsync(this, [self](const source::BluetoothRadioState radio) {
        auto* const s = self.data();
        if (s == nullptr) { return; }
        s->probeInFlight_ = false;
        if (radio.present != s->present_ || radio.enabled != s->enabled_) {
            s->present_ = radio.present;
            s->enabled_ = radio.enabled;
            Q_EMIT s->stateChanged();
        }
        auto* const cur = self.data();
        if (cur != nullptr && cur->probePending_) {
            cur->probePending_ = false;
            cur->refresh();
        }
    });
}

} // namespace dish::source::system
