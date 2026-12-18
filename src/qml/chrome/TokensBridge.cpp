// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/TokensBridge.h"

#include "UI/FontStacks.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QVariant>

#include <cmath>
#include <optional>

namespace dish::chrome {

namespace {

QVariant unwrapVariant(const QDBusVariant& raw) {
    const QVariant outer = raw.variant();
    if (outer.canConvert<QDBusVariant>()) { return outer.value<QDBusVariant>().variant(); }
    return outer;
}

QVariant readPortalSetting(const QString& ns, const QString& key) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return {}; }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("Read"));
    call << ns << key;
    const QDBusMessage reply = bus.call(call, QDBus::Block, /*timeoutMs=*/300);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) { return {}; }
    return unwrapVariant(reply.arguments().first().value<QDBusVariant>());
}

bool portalServiceRegistered(const QDBusConnection& bus) {
    if (!bus.isConnected()) { return false; }
    QDBusConnectionInterface* iface = bus.interface();
    if (iface == nullptr) { return false; }
    return iface->isServiceRegistered(QStringLiteral("org.freedesktop.portal.Desktop")).value();
}

std::optional<bool> portalAppearanceReducedMotion() {
    return ui::parsePortalReducedMotion(readPortalSetting(
        QStringLiteral("org.freedesktop.appearance"), QStringLiteral("reduced-motion")));
}

std::optional<bool> portalGnomeAnimationsEnabled() {
    const QVariant value = readPortalSetting(QStringLiteral("org.gnome.desktop.interface"),
                                             QStringLiteral("enable-animations"));
    if (!value.isValid()) { return std::nullopt; }
    return value.toBool();
}

std::optional<bool> portalKdeAnimationsEnabled() {
    return kdeAnimationsEnabledFor(readPortalSetting(QStringLiteral("org.kde.kdeglobals.KDE"),
                                                     QStringLiteral("AnimationDurationFactor")));
}

std::optional<bool> kdeDiskAnimationsEnabled() {
    const QString config =
        QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals"));
    if (config.isEmpty()) { return std::nullopt; }
    QSettings globals(config, QSettings::IniFormat);
    return kdeAnimationsEnabledFor(globals.value(QStringLiteral("KDE/AnimationDurationFactor")));
}

bool probeReducedMotion() {
    return reducedMotionFromLadder(portalAppearanceReducedMotion, portalGnomeAnimationsEnabled,
                                   portalKdeAnimationsEnabled, kdeDiskAnimationsEnabled);
}

} // namespace

TokensBridge::TokensBridge(QObject* parent)
    : QObject(parent), motion_(probeReducedMotion()), systemTextScale_(ui::detectSystemTextScale()),
      sansFamily_(ui::preferredSansFamily()), monoFamily_(ui::preferredMonoFamily()),
      box_(ui::computeBoxMetrics(systemTextScale_)) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        const bool connected = bus.connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("SettingChanged"),
            this, SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
        portalSubscribed_ = connected && portalServiceRegistered(bus);
    }
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        app->installEventFilter(this);
    }
}

TokensBridge::~TokensBridge() {
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        app->removeEventFilter(this);
    }
}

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
    refreshFontFamilies();
}

void TokensBridge::setUiScaleOverride(double scale) {
    const double normalized =
        (std::isfinite(scale) && scale > 0.0) ? ui::clampTextScale(scale) : 0.0;
    if (std::abs(normalized - uiScaleOverride_) <= 1e-4) { return; }
    uiScaleOverride_ = normalized;
    recomputeBox();
}

bool TokensBridge::eventFilter(QObject* watched, QEvent* event) {
    if (event != nullptr && event->type() == QEvent::ApplicationFontChange) {
        refreshFontFamilies();
    }
    return QObject::eventFilter(watched, event);
}

void TokensBridge::applyPortalSetting(const QString& ns, const QString& key,
                                      const QVariant& value) {
    if (ns == QStringLiteral("org.freedesktop.appearance") &&
        key == QStringLiteral("reduced-motion")) {
        if (const auto parsed = ui::parsePortalReducedMotion(value)) {
            portalReducedMotion_ = *parsed;
            applyReducedMotionFromCache();
        }
        return;
    }
    if (ns == QStringLiteral("org.gnome.desktop.interface")) {
        if (key == QStringLiteral("enable-animations")) {
            if (value.isValid()) {
                gnomeAnimationsEnabled_ = value.toBool();
                applyReducedMotionFromCache();
            }
            return;
        }
        if (key == QStringLiteral("text-scaling-factor")) {
            bool ok = false;
            const double factor = value.toDouble(&ok);
            if (ok && factor > 0.0) {
                gnomeTextScale_ = ui::clampTextScale(factor);
                applyTextScaleFromCache();
            }
            return;
        }
    }
    if (ns == QStringLiteral("org.kde.kdeglobals.KDE") &&
        key == QStringLiteral("AnimationDurationFactor")) {
        if (const auto parsed = kdeAnimationsEnabledFor(value)) {
            kdePortalAnimationsEnabled_ = *parsed;
            applyReducedMotionFromCache();
        }
        return;
    }
    if (ns == QStringLiteral("org.kde.kdeglobals.General") && key == QStringLiteral("font")) {
        if (const auto parsed = ui::parseKdeFontScale(value.toString())) {
            kdePortalTextScale_ = *parsed;
            applyTextScaleFromCache();
        }
    }
}

void TokensBridge::onPortalSettingChanged(const QString& ns, const QString& key,
                                          const QDBusVariant& value) {
    applyPortalSetting(ns, key, unwrapVariant(value));
}

void TokensBridge::applyReducedMotionFromCache() {
    const bool reduced = reducedMotionFromLadder(
        [this]() { return portalReducedMotion_; }, [this]() { return gnomeAnimationsEnabled_; },
        [this]() { return kdePortalAnimationsEnabled_; }, kdeDiskAnimationsEnabled);
    if (motion_.update(reduced)) { emit reducedMotionChanged(); }
}

void TokensBridge::applyTextScaleFromCache() {
    const double next = gnomeTextScale_.has_value()       ? *gnomeTextScale_
                        : kdePortalTextScale_.has_value() ? *kdePortalTextScale_
                                                          : 1.0;
    if (std::abs(next - systemTextScale_) > 1e-4) {
        systemTextScale_ = next;
        recomputeBox();
    }
}

void TokensBridge::refreshFontFamilies() {
    const QString nextSans = ui::preferredSansFamily();
    const QString nextMono = ui::preferredMonoFamily();
    if (nextSans == sansFamily_ && nextMono == monoFamily_) { return; }
    sansFamily_ = nextSans;
    monoFamily_ = nextMono;
    emit fontFamilyChanged();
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
