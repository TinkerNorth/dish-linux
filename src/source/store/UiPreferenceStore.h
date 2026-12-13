// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// UiPreferenceStore — small persisted UI-shell preferences (navigation rail
// collapsed state, user UI scale override, and editable device display name),
// republished reactively so the shell and network layer re-read on a flip.

#pragma once

#include "architecture/StateSource.h"

#include <QSettings>
#include <QString>

#include <cmath>
#include <memory>

namespace dish::source {

// ==-comparable so distinct-until-changed suppresses no-op re-emits.
struct UiPreferences {
    bool railCollapsed = false;
    // 0.0 means follow the desktop's text-scaling factor; otherwise 1.0..2.25.
    double uiScale = 0.0;
    // Empty means fall back to the local host name.
    QString deviceName;

    bool operator==(const UiPreferences& o) const {
        return railCollapsed == o.railCollapsed && std::abs(uiScale - o.uiScale) <= 1e-4 &&
               deviceName == o.deviceName;
    }
    bool operator!=(const UiPreferences& o) const { return !(*this == o); }
};

class UiPreferenceStore : public arch::StateSource<UiPreferences> {
  public:
    static constexpr const char* kKeyRailCollapsed = "ui_rail_collapsed";
    static constexpr const char* kKeyUiScale = "ui_scale";
    static constexpr const char* kKeyDeviceName = "ui_device_name";

    UiPreferenceStore() : UiPreferenceStore(std::make_unique<QSettings>()) {}

    explicit UiPreferenceStore(std::unique_ptr<QSettings> settings)
        : arch::StateSource<UiPreferences>(readInitial(*settings)), settings_(std::move(settings)) {
    }

    bool railCollapsed() const { return state().value().railCollapsed; }
    double uiScale() const { return state().value().uiScale; }
    QString deviceName() const { return state().value().deviceName; }

    // Persist + republish; idempotent (a repeat set does not re-emit).
    void setRailCollapsed(bool collapsed) {
        UiPreferences next = state().value();
        if (next.railCollapsed == collapsed) { return; }
        next.railCollapsed = collapsed;
        settings_->setValue(QLatin1String(kKeyRailCollapsed), collapsed);
        settings_->sync();
        setState(next);
    }

    void setUiScale(double scale) {
        const double normalized =
            (std::isfinite(scale) && scale >= 1.0) ? std::min(scale, 2.25) : 0.0;
        UiPreferences next = state().value();
        if (std::abs(next.uiScale - normalized) <= 1e-4) { return; }
        next.uiScale = normalized;
        settings_->setValue(QLatin1String(kKeyUiScale), normalized);
        settings_->sync();
        setState(next);
    }

    void setDeviceName(const QString& name) {
        const QString trimmed = name.trimmed();
        UiPreferences next = state().value();
        if (next.deviceName == trimmed) { return; }
        next.deviceName = trimmed;
        settings_->setValue(QLatin1String(kKeyDeviceName), trimmed);
        settings_->sync();
        setState(next);
    }

  private:
    static UiPreferences readInitial(QSettings& settings) {
        UiPreferences initial;
        initial.railCollapsed = settings.value(QLatin1String(kKeyRailCollapsed), false).toBool();
        bool ok = false;
        const double rawScale = settings.value(QLatin1String(kKeyUiScale), 0.0).toDouble(&ok);
        initial.uiScale =
            (ok && std::isfinite(rawScale) && rawScale >= 1.0) ? std::min(rawScale, 2.25) : 0.0;
        initial.deviceName =
            settings.value(QLatin1String(kKeyDeviceName), QString()).toString().trimmed();
        return initial;
    }

    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
