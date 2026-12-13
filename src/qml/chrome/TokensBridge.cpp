// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/TokensBridge.h"

#include "UI/FontStacks.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QSettings>
#include <QStandardPaths>
#include <QVariant>

#include <cmath>
#include <optional>

namespace dish::chrome {

namespace {

std::optional<bool> portalAnimationsEnabled() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return std::nullopt; }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("Read"));
    call << QStringLiteral("org.gnome.desktop.interface") << QStringLiteral("enable-animations");
    const QDBusMessage reply = bus.call(call, QDBus::Block, /*timeoutMs=*/300);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        return std::nullopt;
    }
    const QVariant outer = reply.arguments().first().value<QDBusVariant>().variant();
    const QVariant value =
        outer.canConvert<QDBusVariant>() ? outer.value<QDBusVariant>().variant() : outer;
    if (!value.isValid()) { return std::nullopt; }
    return value.toBool();
}

std::optional<bool> kdeAnimationsEnabled() {
    const QString config =
        QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals"));
    if (config.isEmpty()) { return std::nullopt; }
    QSettings globals(config, QSettings::IniFormat);
    return kdeAnimationsEnabledFor(globals.value(QStringLiteral("KDE/AnimationDurationFactor")));
}

bool probeReducedMotion() {
    return reducedMotionFrom(portalAnimationsEnabled, kdeAnimationsEnabled);
}

} // namespace

TokensBridge::TokensBridge(QObject* parent)
    : QObject(parent), motion_(probeReducedMotion()), systemTextScale_(ui::detectSystemTextScale()),
      box_(ui::computeBoxMetrics(systemTextScale_)) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                    QStringLiteral("/org/freedesktop/portal/desktop"),
                    QStringLiteral("org.freedesktop.portal.Settings"),
                    QStringLiteral("SettingChanged"), this,
                    SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
    }
}

QString TokensBridge::monoFamily() const { return ui::preferredMonoFamily(); }

QString TokensBridge::sansFamily() const { return ui::preferredSansFamily(); }

bool TokensBridge::shouldCollapseRail(int windowWidth) const {
    return ui::shouldCollapseRail(windowWidth, box_.scale);
}

void TokensBridge::refreshMotionPreference() {
    if (motion_.update(probeReducedMotion())) { emit reducedMotionChanged(); }
}

void TokensBridge::refreshDesktopPreferences() {
    refreshMotionPreference();
    const double nextSystem = ui::detectSystemTextScale();
    if (std::abs(nextSystem - systemTextScale_) > 1e-4) {
        systemTextScale_ = nextSystem;
        recomputeBox();
    }
}

void TokensBridge::setUiScaleOverride(double scale) {
    const double normalized =
        (std::isfinite(scale) && scale > 0.0) ? ui::clampTextScale(scale) : 0.0;
    if (std::abs(normalized - uiScaleOverride_) <= 1e-4) { return; }
    uiScaleOverride_ = normalized;
    recomputeBox();
}

void TokensBridge::onPortalSettingChanged(const QString& ns, const QString& key,
                                          const QDBusVariant&) {
    if (ns == QStringLiteral("org.gnome.desktop.interface") &&
        (key == QStringLiteral("enable-animations") ||
         key == QStringLiteral("text-scaling-factor"))) {
        refreshDesktopPreferences();
    }
}

void TokensBridge::recomputeBox() {
    const double effective = uiScaleOverride_ > 0.0 ? uiScaleOverride_ : systemTextScale_;
    const ui::BoxMetrics next = ui::computeBoxMetrics(effective);
    if (std::abs(next.scale - box_.scale) > 1e-4 || next.width != box_.width ||
        next.controllerHeight != box_.controllerHeight || next.pcHeight != box_.pcHeight) {
        box_ = next;
        emit scaleChanged();
    }
}

} // namespace dish::chrome
