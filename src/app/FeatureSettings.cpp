// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/FeatureSettings.h"
#include "repository/AppSettings.h"

#include <QCoreApplication>
#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace dish {

namespace {

// Persisted verbatim, and shared with the other Dish clients: do not rename.
constexpr const char* kLightbarModeKey = "feature_lightbar_mode";
constexpr const char* kLightbarDisabledSlotsKey = "feature_lightbar_disabled_slots";
constexpr const char* kMotionEnabledKey = "feature_motion_enabled";
constexpr const char* kRumbleEnabledKey = "feature_rumble_enabled";
constexpr const char* kTouchpadEnabledKey = "feature_touchpad_enabled";
constexpr const char* kPumpSpinKey = "input/pumpSpin";
constexpr const char* kPumpPeriodUsKey = "input/pumpPeriodUs";
constexpr const char* kLightbarFollowGame = "followGame";
constexpr const char* kLightbarOff = "off";

} // namespace

QString lightbarModeToKey(LightbarMode mode) {
    switch (mode) {
    case LightbarMode::Off:
        return QString::fromLatin1(kLightbarOff);
    case LightbarMode::FollowGame:
        break;
    }
    return QString::fromLatin1(kLightbarFollowGame);
}

LightbarMode lightbarModeFromKey(const QString& key) {
    if (key == QLatin1String(kLightbarOff)) { return LightbarMode::Off; }
    return LightbarMode::FollowGame;
}

QString lightbarModeLabel(LightbarMode mode) {
    switch (mode) {
    case LightbarMode::Off:
        return QCoreApplication::translate("FeatureSettings", "Off");
    case LightbarMode::FollowGame:
        break;
    }
    return QCoreApplication::translate("FeatureSettings", "Follow game");
}

FeatureSettings::FeatureSettings(QObject* parent)
    : FeatureSettings(repository::makeSettings(), parent) {}

FeatureSettings::FeatureSettings(std::unique_ptr<QSettings> settings, QObject* parent)
    : QObject(parent), settings_(std::move(settings)) {
    load();
}

FeatureSettings::~FeatureSettings() = default;

void FeatureSettings::load() {
    const auto raw = settings_->value(QLatin1String(kLightbarModeKey)).toString();
    lightbarMode_ = lightbarModeFromKey(raw);
    lightbarFollowGame_.store(lightbarMode_ == LightbarMode::FollowGame, std::memory_order_relaxed);

    lightbarDisabledSlots_.clear();
    const QStringList disabledSlots =
        settings_->value(QLatin1String(kLightbarDisabledSlotsKey)).toStringList();
    for (const QString& slotId : disabledSlots) {
        if (!slotId.isEmpty()) { lightbarDisabledSlots_.insert(slotId); }
    }

    motionEnabled_ = settings_->value(QLatin1String(kMotionEnabledKey), true).toBool();
    motionEnabledAtomic_.store(motionEnabled_, std::memory_order_relaxed);

    rumbleEnabled_ = settings_->value(QLatin1String(kRumbleEnabledKey), true).toBool();
    rumbleEnabledAtomic_.store(rumbleEnabled_, std::memory_order_relaxed);

    touchpadEnabled_ = settings_->value(QLatin1String(kTouchpadEnabledKey), true).toBool();
    touchpadEnabledAtomic_.store(touchpadEnabled_, std::memory_order_relaxed);

    const QVariant periodUs = settings_->value(QLatin1String(kPumpPeriodUsKey));
    bool periodOk = false;
    const qlonglong period = periodUs.toLongLong(&periodOk);
    pumpPolicy_ = input::pump::policyFromSettings(
        settings_->value(QLatin1String(kPumpSpinKey), false).toBool(),
        periodOk ? std::optional<std::int64_t>(period) : std::nullopt);
}

void FeatureSettings::setLightbarMode(LightbarMode mode) {
    if (mode == lightbarMode_) { return; }
    lightbarMode_ = mode;
    lightbarFollowGame_.store(mode == LightbarMode::FollowGame, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kLightbarModeKey), lightbarModeToKey(mode));
    emit changed();
}

void FeatureSettings::saveSlotLightbarOverrides() {
    QStringList sorted = lightbarDisabledSlots_.values();
    std::sort(sorted.begin(), sorted.end());
    settings_->setValue(QLatin1String(kLightbarDisabledSlotsKey), sorted);
}

bool FeatureSettings::slotLightbarFollowGame(const QString& slotId) const {
    if (slotId.isEmpty()) { return true; }
    return !lightbarDisabledSlots_.contains(slotId);
}

void FeatureSettings::setSlotLightbarFollowGame(const QString& slotId, bool followGame) {
    if (slotId.isEmpty()) { return; }
    const bool currentlyOn = !lightbarDisabledSlots_.contains(slotId);
    if (currentlyOn == followGame) { return; }
    if (followGame) {
        lightbarDisabledSlots_.remove(slotId);
    } else {
        lightbarDisabledSlots_.insert(slotId);
    }
    saveSlotLightbarOverrides();
    emit changed();
}

void FeatureSettings::forgetSlotLightbar(const QString& slotId) {
    if (slotId.isEmpty() || !lightbarDisabledSlots_.remove(slotId)) { return; }
    saveSlotLightbarOverrides();
    emit changed();
}

void FeatureSettings::carrySlotLightbar(const QString& fromSlotId, const QString& toSlotId) {
    if (fromSlotId.isEmpty() || toSlotId.isEmpty() || fromSlotId == toSlotId) { return; }
    if (!lightbarDisabledSlots_.contains(fromSlotId)) { return; }
    if (lightbarDisabledSlots_.contains(toSlotId)) { return; }
    lightbarDisabledSlots_.insert(toSlotId);
    saveSlotLightbarOverrides();
    emit changed();
}

void FeatureSettings::setMotionEnabled(bool enabled) {
    if (enabled == motionEnabled_) { return; }
    motionEnabled_ = enabled;
    motionEnabledAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kMotionEnabledKey), enabled);
    emit changed();
}

void FeatureSettings::setRumbleEnabled(bool enabled) {
    if (enabled == rumbleEnabled_) { return; }
    rumbleEnabled_ = enabled;
    rumbleEnabledAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kRumbleEnabledKey), enabled);
    emit changed();
}

void FeatureSettings::setTouchpadEnabled(bool enabled) {
    if (enabled == touchpadEnabled_) { return; }
    touchpadEnabled_ = enabled;
    touchpadEnabledAtomic_.store(enabled, std::memory_order_relaxed);
    settings_->setValue(QLatin1String(kTouchpadEnabledKey), enabled);
    emit changed();
}

} // namespace dish
