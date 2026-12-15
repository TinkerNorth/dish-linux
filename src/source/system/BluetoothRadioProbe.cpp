// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/BluetoothRadioProbe.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDir>
#include <QObject>
#include <QPointer>
#include <QVariant>
#include <vector>

namespace dish::source {

namespace {

constexpr auto kBluezService = "org.bluez";
constexpr auto kObjectManagerInterface = "org.freedesktop.DBus.ObjectManager";
constexpr auto kAdapterInterface = "org.bluez.Adapter1";
constexpr int kBluezTimeoutMs = 300;

bool readAdapterPowered(const QDBusArgument& arg) {
    if (arg.currentType() != QDBusArgument::MapType) { return false; }
    bool powered = false;
    arg.beginMap();
    while (!arg.atEnd()) {
        arg.beginMapEntry();
        QString key;
        QDBusVariant value;
        arg >> key >> value;
        if (key == QLatin1String("Powered") && value.variant().isValid() &&
            value.variant().toBool()) {
            powered = true;
        }
        arg.endMapEntry();
    }
    arg.endMap();
    return powered;
}

void skipMap(const QDBusArgument& arg) {
    if (arg.currentType() != QDBusArgument::MapType) {
        static_cast<void>(arg.asVariant());
        return;
    }
    arg.beginMap();
    while (!arg.atEnd()) {
        arg.beginMapEntry();
        QString key;
        QDBusVariant value;
        arg >> key >> value;
        arg.endMapEntry();
    }
    arg.endMap();
}

std::vector<reducer::BluezAdapterProps> parseAdaptersFromReply(const QDBusMessage& reply) {
    std::vector<reducer::BluezAdapterProps> adapters;
    if (reply.arguments().isEmpty()) { return adapters; }
    const QVariant& first = reply.arguments().constFirst();
    if (!first.canConvert<QDBusArgument>()) { return adapters; }
    const auto root = first.value<QDBusArgument>();
    if (root.currentType() != QDBusArgument::MapType) { return adapters; }

    root.beginMap();
    while (!root.atEnd()) {
        root.beginMapEntry();
        QDBusObjectPath objectPath;
        root >> objectPath;
        if (root.currentType() == QDBusArgument::MapType) {
            root.beginMap();
            while (!root.atEnd()) {
                root.beginMapEntry();
                QString iface;
                root >> iface;
                if (iface == QLatin1String(kAdapterInterface)) {
                    adapters.push_back(reducer::BluezAdapterProps{readAdapterPowered(root)});
                } else {
                    skipMap(root);
                }
                root.endMapEntry();
            }
            root.endMap();
        } else {
            static_cast<void>(root.asVariant());
        }
        root.endMapEntry();
    }
    root.endMap();
    return adapters;
}

} // namespace

bool bluetoothSysfsPresent() {
    const QDir sysfs(QStringLiteral("/sys/class/bluetooth"));
    return sysfs.exists() && !sysfs.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
}

void probeBluetoothRadioAsync(QObject* context, BluetoothRadioCallback done) {
    if (!done) { return; }
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        done(reducer::classifyBluetoothRadio(/*dbusOk=*/false, {}, bluetoothSysfsPresent()));
        return;
    }

    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(kBluezService), QStringLiteral("/"),
        QLatin1String(kObjectManagerInterface), QStringLiteral("GetManagedObjects"));
    QDBusPendingCall pending = bus.asyncCall(call, kBluezTimeoutMs);
    auto* watcher = new QDBusPendingCallWatcher(pending, context);
    QPointer<QObject> guard(context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                     [watcher, guard, context, callback = std::move(done)]() {
                         const QDBusMessage reply = watcher->reply();
                         watcher->deleteLater();
                         if (context != nullptr && guard.isNull()) { return; }
                         const bool dbusOk = reply.type() == QDBusMessage::ReplyMessage;
                         const auto adapters = dbusOk ? parseAdaptersFromReply(reply)
                                                      : std::vector<reducer::BluezAdapterProps>{};
                         callback(reducer::classifyBluetoothRadio(dbusOk, adapters,
                                                                  bluetoothSysfsPresent()));
                     });
}

} // namespace dish::source
