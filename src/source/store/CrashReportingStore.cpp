// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppSettings.h"
#include "source/store/CrashReportingStore.h"

#include <QSettings>

namespace dish::source {

bool CrashReportingStore::readInitial(QSettings& settings) {
    // Absent -> kDefaultEnabled (false): collection is opt-in (D-72).
    return settings.value(QLatin1String(kKeyCollectionEnabled), kDefaultEnabled).toBool();
}

CrashReportingStore::CrashReportingStore() : CrashReportingStore(repository::makeSettings()) {}

CrashReportingStore::CrashReportingStore(std::unique_ptr<QSettings> settings)
    : arch::StateSource<bool>(readInitial(*settings)), settings_(std::move(settings)) {}

CrashReportingStore::~CrashReportingStore() = default;

void CrashReportingStore::setEnabled(bool enabled) {
    settings_->setValue(QLatin1String(kKeyCollectionEnabled), enabled);
    setState(enabled);
}

} // namespace dish::source
