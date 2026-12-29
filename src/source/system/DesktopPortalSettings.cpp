// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/DesktopPortalSettings.h"

#include <QDBusConnection>
#include <QDBusVariant>
#include <QSettings>
#include <QStandardPaths>

namespace dish::source::system {

namespace {

QVariant unwrapPortalVariant(const QDBusVariant& raw) {
    const QVariant outer = raw.variant();
    if (outer.canConvert<QDBusVariant>()) { return outer.value<QDBusVariant>().variant(); }
    return outer;
}

} // namespace

DesktopPortalWatcher::DesktopPortalWatcher(bool portalAvailable, QObject* parent)
    : QObject(parent) {
    if (!portalAvailable) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        subscribed_ = bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                                  QStringLiteral("/org/freedesktop/portal/desktop"),
                                  QStringLiteral("org.freedesktop.portal.Settings"),
                                  QStringLiteral("SettingChanged"), this,
                                  SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
    }
}

void DesktopPortalWatcher::onPortalSettingChanged(const QString& ns, const QString& key,
                                                  const QDBusVariant& value) {
    Q_EMIT settingChanged(ns, key, unwrapPortalVariant(value));
}

std::optional<double> readKdeDiskAnimationDurationFactor() {
    const QString config =
        QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals"));
    if (config.isEmpty()) { return std::nullopt; }
    QSettings globals(config, QSettings::IniFormat);
    const QVariant raw = globals.value(QStringLiteral("KDE/AnimationDurationFactor"));
    if (!raw.isValid()) { return std::nullopt; }
    bool numeric = false;
    const double factor = raw.toDouble(&numeric);
    if (!numeric) { return std::nullopt; }
    return factor;
}

} // namespace dish::source::system
