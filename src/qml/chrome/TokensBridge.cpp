// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/TokensBridge.h"

#include "UI/FontStacks.h"

#include <QAccessible>
#include <QCoreApplication>
#include <QDBusConnection>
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

std::optional<bool> portalAppearanceReducedMotion() {
    return ui::parsePortalReducedMotion(ui::cachedPortalSetting(
        QStringLiteral("org.freedesktop.appearance"), QStringLiteral("reduced-motion")));
}

std::optional<bool> portalGnomeAnimationsEnabled() {
    const QVariant value = ui::cachedPortalSetting(QStringLiteral("org.gnome.desktop.interface"),
                                                   QStringLiteral("enable-animations"));
    if (!value.isValid()) { return std::nullopt; }
    return value.toBool();
}

std::optional<bool> portalKdeAnimationsEnabled() {
    return kdeAnimationsEnabledFor(ui::cachedPortalSetting(
        QStringLiteral("org.kde.kdeglobals.KDE"), QStringLiteral("AnimationDurationFactor")));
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

std::optional<bool> portalGnomeScreenReaderEnabled() {
    const QVariant value =
        ui::cachedPortalSetting(QStringLiteral("org.gnome.desktop.a11y.applications"),
                                QStringLiteral("screen-reader-enabled"));
    if (!value.isValid()) { return std::nullopt; }
    return value.toBool();
}

bool probeScreenReaderActive(std::optional<bool> gnomePortal) {
    if (QAccessible::isActive()) { return true; }
    return gnomePortal.value_or(false);
}

} // namespace

TokensBridge::TokensBridge(QObject* parent)
    : QObject(parent), motion_(probeReducedMotion()),
      gnomeScreenReaderEnabled_(portalGnomeScreenReaderEnabled()),
      systemTextScale_(ui::detectSystemTextScale()), sansFamily_(ui::preferredSansFamily()),
      monoFamily_(ui::preferredMonoFamily()), box_(ui::computeBoxMetrics(systemTextScale_)) {
    screenReaderActive_ = probeScreenReaderActive(gnomeScreenReaderEnabled_);
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected() && ui::portalDesktopAvailable()) {
        const bool connected = bus.connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("SettingChanged"),
            this, SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
        portalSubscribed_ = connected;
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

QFont TokensBridge::monoTabularFont() const {
    QFont font(monoFamily_);
    font.setPixelSize(textMonoDetail());
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    font.setFeature(QFont::Tag("tnum"), 1);
#endif
    return font;
}

void TokensBridge::setWindowVisible(bool visible) {
    if (visible == windowVisible_) { return; }
    windowVisible_ = visible;
    emit windowVisibleChanged();
}

bool TokensBridge::shouldCollapseRail(int windowWidth) const {
    return ui::shouldCollapseRail(windowWidth, box_.scale);
}

void TokensBridge::refreshMotionPreference() {
    if (motion_.update(probeReducedMotion())) { emit reducedMotionChanged(); }
}

void TokensBridge::refreshScreenReaderState() {
    if (const auto portalVal = portalGnomeScreenReaderEnabled()) {
        gnomeScreenReaderEnabled_ = *portalVal;
    }
    applyScreenReaderFromCache();
}

void TokensBridge::applyCachedDesktopPreferences() {
    refreshMotionPreference();
    refreshScreenReaderState();
    const double nextSystem = ui::detectSystemTextScale();
    if (std::abs(nextSystem - systemTextScale_) > 1e-4) {
        systemTextScale_ = nextSystem;
        recomputeBox();
    }
    refreshFontFamilies();
}

void TokensBridge::refreshDesktopPreferences() {
    applyCachedDesktopPreferences();
    if (!portalSubscribed_ && ui::portalDesktopAvailable()) {
        ui::refreshPortalSettingsAsync(this, [this]() { applyCachedDesktopPreferences(); });
    }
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
        return;
    }
    if (ns == QStringLiteral("org.gnome.desktop.a11y.applications") &&
        key == QStringLiteral("screen-reader-enabled")) {
        if (value.isValid()) {
            gnomeScreenReaderEnabled_ = value.toBool();
            applyScreenReaderFromCache();
        }
    }
}

void TokensBridge::onPortalSettingChanged(const QString& ns, const QString& key,
                                          const QDBusVariant& value) {
    const QVariant unwrapped = unwrapVariant(value);
    ui::updateCachedPortalSetting(ns, key, unwrapped);
    applyPortalSetting(ns, key, unwrapped);
}

void TokensBridge::applyReducedMotionFromCache() {
    const bool reduced = reducedMotionFromLadder(
        [this]() { return portalReducedMotion_; }, [this]() { return gnomeAnimationsEnabled_; },
        [this]() { return kdePortalAnimationsEnabled_; }, kdeDiskAnimationsEnabled);
    if (motion_.update(reduced)) { emit reducedMotionChanged(); }
}

void TokensBridge::applyScreenReaderFromCache() {
    const bool next = probeScreenReaderActive(gnomeScreenReaderEnabled_);
    if (next == screenReaderActive_) { return; }
    screenReaderActive_ = next;
    emit screenReaderActiveChanged();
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
    emit monoTabularFontChanged();
}

void TokensBridge::recomputeBox() {
    const double effective = uiScaleOverride_ > 0.0 ? uiScaleOverride_ : systemTextScale_;
    const ui::BoxMetrics next = ui::computeBoxMetrics(effective);
    if (std::abs(next.scale - box_.scale) > 1e-4 || next.width != box_.width ||
        next.controllerHeight != box_.controllerHeight ||
        next.bindingHeight != box_.bindingHeight || next.pcHeight != box_.pcHeight) {
        box_ = next;
        emit scaleChanged();
        emit monoTabularFontChanged();
    }
}

} // namespace dish::chrome
