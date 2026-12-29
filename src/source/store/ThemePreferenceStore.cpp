// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Util/LocalizedCopy.h"
#include "repository/AppSettings.h"
#include "source/store/ThemePreferenceStore.h"

#include <QSettings>

namespace dish::source {

namespace {
// Storage tokens — kept verbatim from android (cross-client schema). Add new
// values, never rename existing ones.
constexpr const char* kStorageSystem = "system";
constexpr const char* kStorageLight = "light";
constexpr const char* kStorageDark = "dark";
} // namespace

QString themeModeToStorage(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Light:
        return QString::fromLatin1(kStorageLight);
    case ThemeMode::Dark:
        return QString::fromLatin1(kStorageDark);
    case ThemeMode::System:
        break;
    }
    return QString::fromLatin1(kStorageSystem);
}

ThemeMode themeModeFromStorage(const QString& value) {
    // Exact-token match; everything else (empty, typo, forward-newer) -> System,
    // matching android's fromStorageValue(else -> SYSTEM).
    if (value == QLatin1String(kStorageLight)) { return ThemeMode::Light; }
    if (value == QLatin1String(kStorageDark)) { return ThemeMode::Dark; }
    return ThemeMode::System;
}

QString themeModeLabel(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Light:
        return util::localizedCopy(util::CopyKey::ThemeLight);
    case ThemeMode::Dark:
        return util::localizedCopy(util::CopyKey::ThemeDark);
    case ThemeMode::System:
        break;
    }
    return util::localizedCopy(util::CopyKey::ThemeSystem);
}

ThemeMode ThemePreferenceStore::readInitial(QSettings& settings) {
    return themeModeFromStorage(settings.value(QLatin1String(kKeyThemeMode)).toString());
}

ThemePreferenceStore::ThemePreferenceStore() : ThemePreferenceStore(repository::makeSettings()) {}

ThemePreferenceStore::ThemePreferenceStore(std::unique_ptr<QSettings> settings)
    : arch::StateSource<ThemeMode>(readInitial(*settings)), settings_(std::move(settings)) {}

ThemePreferenceStore::~ThemePreferenceStore() = default;

void ThemePreferenceStore::setMode(ThemeMode mode) {
    settings_->setValue(QLatin1String(kKeyThemeMode), themeModeToStorage(mode));
    // setState publishes only on a real transition (Observable ==-compare), so a
    // redundant setMode does not re-emit — the android distinct-until-changed
    // contract.
    setState(mode);
}

} // namespace dish::source
