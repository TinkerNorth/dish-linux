// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// UiPreferenceStore — small persisted UI-shell preferences (navigation rail
// collapsed state, user UI scale override, editable device display name, and
// Wayland-safe window size/maximized state — never (x, y) position),
// republished reactively so the shell and network layer re-read on a flip.

#pragma once

#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "architecture/StateSource.h"

#include <QSettings>
#include <QString>

#include <algorithm>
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
    // 0 means no saved override (use clamped default launch size). Never (x, y).
    int windowWidth = 0;
    int windowHeight = 0;
    bool windowMaximized = false;
    // D-94 dedicated Play window size only (never (x, y) on Wayland).
    int playWindowWidth = 0;
    int playWindowHeight = 0;
    // D-96 opt-in 2 Hz stream telemetry HUD (Off by default, persisted per device).
    bool playTelemetryHudEnabled = false;

    bool operator==(const UiPreferences& o) const {
        return railCollapsed == o.railCollapsed && std::abs(uiScale - o.uiScale) <= 1e-4 &&
               deviceName == o.deviceName && windowWidth == o.windowWidth &&
               windowHeight == o.windowHeight && windowMaximized == o.windowMaximized &&
               playWindowWidth == o.playWindowWidth && playWindowHeight == o.playWindowHeight &&
               playTelemetryHudEnabled == o.playTelemetryHudEnabled;
    }
    bool operator!=(const UiPreferences& o) const { return !(*this == o); }
};

class UiPreferenceStore : public arch::StateSource<UiPreferences> {
  public:
    static constexpr const char* kKeyRailCollapsed = "ui_rail_collapsed";
    static constexpr const char* kKeyUiScale = "ui_scale";
    static constexpr const char* kKeyDeviceName = "ui_device_name";
    static constexpr const char* kKeyWindowWidth = "ui_window_width";
    static constexpr const char* kKeyWindowHeight = "ui_window_height";
    static constexpr const char* kKeyWindowMaximized = "ui_window_maximized";
    static constexpr const char* kKeyPlayWindowWidth = "ui_play_window_width";
    static constexpr const char* kKeyPlayWindowHeight = "ui_play_window_height";
    static constexpr const char* kKeyPlayTelemetryHudEnabled = "play_telemetry_hud_enabled";
    static constexpr int kMaxSavedWindowDimension = 16384;

    UiPreferenceStore() : UiPreferenceStore(std::make_unique<QSettings>()) {}

    explicit UiPreferenceStore(std::unique_ptr<QSettings> settings)
        : arch::StateSource<UiPreferences>(readInitial(*settings)), settings_(std::move(settings)) {
    }

    bool railCollapsed() const { return state().value().railCollapsed; }
    double uiScale() const { return state().value().uiScale; }
    QString deviceName() const { return state().value().deviceName; }
    int windowWidth() const { return state().value().windowWidth; }
    int windowHeight() const { return state().value().windowHeight; }
    bool windowMaximized() const { return state().value().windowMaximized; }
    int playWindowWidth() const { return state().value().playWindowWidth; }
    int playWindowHeight() const { return state().value().playWindowHeight; }
    bool playTelemetryHudEnabled() const { return state().value().playTelemetryHudEnabled; }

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

    // Persists only size and maximized state (never screen coordinates, which
    // Wayland forbids clients from controlling).
    void setWindowGeometry(int width, int height, bool maximized) {
        const int normW = normalizeDimension(width, DishTokens::Layout::windowMinWidth);
        const int normH = normalizeDimension(height, DishTokens::Layout::windowMinHeight);
        UiPreferences next = state().value();
        if (next.windowWidth == normW && next.windowHeight == normH &&
            next.windowMaximized == maximized) {
            return;
        }
        next.windowWidth = normW;
        next.windowHeight = normH;
        next.windowMaximized = maximized;
        settings_->setValue(QLatin1String(kKeyWindowWidth), normW);
        settings_->setValue(QLatin1String(kKeyWindowHeight), normH);
        settings_->setValue(QLatin1String(kKeyWindowMaximized), maximized);
        settings_->sync();
        setState(next);
    }

    // Persists only the dedicated Play window's windowed size (D-94 / D-85:
    // never coordinates on Wayland).
    void setPlayWindowSize(int width, int height) {
        const int normW = normalizeDimension(width, ui::kPlayWindowMinWidth);
        const int normH = normalizeDimension(height, ui::kPlayWindowMinHeight);
        UiPreferences next = state().value();
        if (next.playWindowWidth == normW && next.playWindowHeight == normH) { return; }
        next.playWindowWidth = normW;
        next.playWindowHeight = normH;
        settings_->setValue(QLatin1String(kKeyPlayWindowWidth), normW);
        settings_->setValue(QLatin1String(kKeyPlayWindowHeight), normH);
        settings_->sync();
        setState(next);
    }

    void setPlayTelemetryHudEnabled(bool enabled) {
        UiPreferences next = state().value();
        if (next.playTelemetryHudEnabled == enabled) { return; }
        next.playTelemetryHudEnabled = enabled;
        settings_->setValue(QLatin1String(kKeyPlayTelemetryHudEnabled), enabled);
        settings_->sync();
        setState(next);
    }

  private:
    static int normalizeDimension(int value, int minValue) {
        if (value <= 0) { return 0; }
        return std::clamp(value, minValue, kMaxSavedWindowDimension);
    }

    static UiPreferences readInitial(QSettings& settings) {
        UiPreferences initial;
        initial.railCollapsed = settings.value(QLatin1String(kKeyRailCollapsed), false).toBool();
        bool ok = false;
        const double rawScale = settings.value(QLatin1String(kKeyUiScale), 0.0).toDouble(&ok);
        initial.uiScale =
            (ok && std::isfinite(rawScale) && rawScale >= 1.0) ? std::min(rawScale, 2.25) : 0.0;
        initial.deviceName =
            settings.value(QLatin1String(kKeyDeviceName), QString()).toString().trimmed();
        bool okW = false;
        const int rawW = settings.value(QLatin1String(kKeyWindowWidth), 0).toInt(&okW);
        initial.windowWidth =
            okW ? normalizeDimension(rawW, DishTokens::Layout::windowMinWidth) : 0;
        bool okH = false;
        const int rawH = settings.value(QLatin1String(kKeyWindowHeight), 0).toInt(&okH);
        initial.windowHeight =
            okH ? normalizeDimension(rawH, DishTokens::Layout::windowMinHeight) : 0;
        initial.windowMaximized =
            settings.value(QLatin1String(kKeyWindowMaximized), false).toBool();
        bool okPlayW = false;
        const int rawPlayW = settings.value(QLatin1String(kKeyPlayWindowWidth), 0).toInt(&okPlayW);
        initial.playWindowWidth =
            okPlayW ? normalizeDimension(rawPlayW, ui::kPlayWindowMinWidth) : 0;
        bool okPlayH = false;
        const int rawPlayH = settings.value(QLatin1String(kKeyPlayWindowHeight), 0).toInt(&okPlayH);
        initial.playWindowHeight =
            okPlayH ? normalizeDimension(rawPlayH, ui::kPlayWindowMinHeight) : 0;
        initial.playTelemetryHudEnabled =
            settings.value(QLatin1String(kKeyPlayTelemetryHudEnabled), false).toBool();
        return initial;
    }

    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
