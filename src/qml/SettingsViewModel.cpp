// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/SettingsViewModel.h"

#include "UI/CrashReport.h"
#include "UI/Theme.h"
#include "UI/licenses/LicenseManifest.h"
#include "Util/Sandbox.h"
#include "composer/BackgroundCoordinator.h"
#include "qml/AppSettingsMaps.h"
#include "source/system/SteamShortcutInstaller.h"
#include "source/system/UdevRuleProbe.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QStyleHints>

#include <utility>

namespace dish::qml {

SettingsViewModel::SettingsViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)) {
    if (deps_.themeStore != nullptr) {
        themeSub_ = deps_.themeStore->state().subscribe(
            [this](const source::ThemeMode&) { Q_EMIT themeModeChanged(); }, false);
    }
    if (deps_.crashStore != nullptr) {
        crashSub_ = deps_.crashStore->state().subscribe(
            [this](bool) { Q_EMIT crashReportingChanged(); }, false);
    }
    if (deps_.backgroundStore != nullptr) {
        backgroundSub_ = deps_.backgroundStore->state().subscribe(
            [this](const source::BackgroundPreferences&) {
                Q_EMIT runInBackgroundChanged();
                Q_EMIT startAtLoginChanged();
            },
            false);
    }
    if (deps_.background != nullptr) {
        QObject::connect(deps_.background,
                         &composer::BackgroundCoordinator::trayAvailabilityChanged, this,
                         [this](bool) { Q_EMIT trayAvailableChanged(); });
    }
    if (deps_.wakeState != nullptr) {
        keepAwakeSub_ = deps_.wakeState->subscribe(
            [this](const composer::WakeState& wake) { onWakeState(wake); }, true);
    }
    if (deps_.keepAwakeStore != nullptr) {
        keepAwakePrefsSub_ = deps_.keepAwakeStore->state().subscribe(
            [this](const reducer::KeepAwakePreferences&) { Q_EMIT keepAwakePrefsChanged(); },
            false);
    }
    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (deps_.themeStore == nullptr ||
                deps_.themeStore->mode() != source::ThemeMode::System) {
                return;
            }
            ui::setActiveAppearance(ui::detectSystemAppearance());
            if (themeAppliedSink_) {
                themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark);
            }
            Q_EMIT themeModeChanged();
        });
    }
}

int SettingsViewModel::themeMode() const {
    return deps_.themeStore != nullptr ? themeModeToInt(deps_.themeStore->mode()) : 2;
}

void SettingsViewModel::setThemeMode(int mode) {
    if (deps_.themeStore != nullptr) { deps_.themeStore->setMode(themeModeFromInt(mode)); }
    if (themeAppliedSink_) { themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark); }
}

bool SettingsViewModel::crashReportingEnabled() const {
    return deps_.crashStore != nullptr && deps_.crashStore->enabled();
}

bool SettingsViewModel::hasCrashReport() const { return crash::hasCrashLog(); }

void SettingsViewModel::setCrashReportingEnabled(bool enabled) {
    if (deps_.crashStore != nullptr) { deps_.crashStore->setEnabled(enabled); }
}

QString SettingsViewModel::crashReportText() const {
    return crash::buildReport(crash::readCrashLog(), QString::fromLocal8Bit(qgetenv("HOME")));
}

void SettingsViewModel::copyCrashReport() const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(crashReportText()); }
}

void SettingsViewModel::openCrashIssue() const {
    QDesktopServices::openUrl(crash::issueUrl(crashReportText()));
}

void SettingsViewModel::discardCrashReport() {
    if (crash::discardCrashLog()) { Q_EMIT crashReportChanged(); }
}

bool SettingsViewModel::runningInFlatpak() const { return util::runningInFlatpak(); }

bool SettingsViewModel::runInBackground() const {
    return deps_.backgroundStore != nullptr && deps_.backgroundStore->runInBackground();
}

void SettingsViewModel::setRunInBackground(bool enabled) {
    if (deps_.backgroundStore != nullptr) { deps_.backgroundStore->setRunInBackground(enabled); }
}

bool SettingsViewModel::startAtLogin() const {
    return deps_.background != nullptr && deps_.background->startAtLogin();
}

void SettingsViewModel::setStartAtLogin(bool enabled) {
    if (deps_.background != nullptr) { deps_.background->setStartAtLogin(enabled); }
}

bool SettingsViewModel::trayAvailable() const {
    return deps_.background != nullptr && deps_.background->trayAvailable();
}

bool SettingsViewModel::trayWatcherPresent() const {
    return deps_.background != nullptr && deps_.background->trayWatcherPresent();
}

QString SettingsViewModel::defaultDeviceName() const {
    return source::system::localMachineHostName();
}

QString SettingsViewModel::deviceName() const {
    if (deps_.uiPrefs == nullptr) { return defaultDeviceName(); }
    const QString saved = deps_.uiPrefs->deviceName();
    return saved.isEmpty() ? defaultDeviceName() : saved;
}

void SettingsViewModel::setDeviceName(const QString& name) {
    if (deps_.uiPrefs == nullptr) { return; }
    deps_.uiPrefs->setDeviceName(name);
    if (deps_.onDeviceNameChanged) { deps_.onDeviceNameChanged(deps_.uiPrefs->deviceName()); }
    Q_EMIT deviceNameChanged();
}

int SettingsViewModel::keepAwakeMode() const {
    return deps_.keepAwakeStore != nullptr ? keepAwakeModeToInt(deps_.keepAwakeStore->mode()) : 1;
}

void SettingsViewModel::setKeepAwakeMode(int mode) {
    if (deps_.keepAwakeStore != nullptr) {
        deps_.keepAwakeStore->setMode(keepAwakeModeFromInt(mode));
    }
}

int SettingsViewModel::keepAwakeTimeoutMinutes() const {
    return deps_.keepAwakeStore != nullptr ? deps_.keepAwakeStore->idleTimeoutMinutes() : 15;
}

void SettingsViewModel::setKeepAwakeTimeoutMinutes(int minutes) {
    if (deps_.keepAwakeStore != nullptr) { deps_.keepAwakeStore->setIdleTimeoutMinutes(minutes); }
}

bool SettingsViewModel::keepDisplayAwake() const {
    return deps_.keepAwakeStore != nullptr && deps_.keepAwakeStore->keepDisplayAwake();
}

void SettingsViewModel::setKeepDisplayAwake(bool enabled) {
    if (deps_.keepAwakeStore != nullptr) { deps_.keepAwakeStore->setKeepDisplayAwake(enabled); }
}

bool SettingsViewModel::keepAwakeWithLidClosed() const {
    return deps_.keepAwakeStore != nullptr && deps_.keepAwakeStore->keepAwakeWithLidClosed();
}

void SettingsViewModel::setKeepAwakeWithLidClosed(bool enabled) {
    if (deps_.keepAwakeStore != nullptr) {
        deps_.keepAwakeStore->setKeepAwakeWithLidClosed(enabled);
    }
}

void SettingsViewModel::onWakeState(const composer::WakeState& wake) {
    const QString token = keepAwakeReachToken(wake.reach);
    const bool reachMoved = token != keepAwakeReach_;
    const bool lidMoved = wake.lid != keepAwakeLid_;
    if (!reachMoved && !lidMoved) { return; }
    keepAwakeReach_ = token;
    keepAwakeLid_ = wake.lid;
    Q_EMIT keepAwakeReachChanged();
    if (deps_.onWakeReachChanged) { deps_.onWakeReachChanged(); }
}

bool SettingsViewModel::playTelemetryHudEnabled() const {
    return deps_.uiPrefs != nullptr && deps_.uiPrefs->playTelemetryHudEnabled();
}

void SettingsViewModel::setPlayTelemetryHudEnabled(bool enabled) {
    setPlayTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
}

QString SettingsViewModel::playTelemetryHudMode() const {
    return deps_.uiPrefs != nullptr ? deps_.uiPrefs->playTelemetryHudMode() : QStringLiteral("off");
}

void SettingsViewModel::setPlayTelemetryHudMode(const QString& mode) {
    if (deps_.uiPrefs == nullptr) { return; }
    const QString prevMode = deps_.uiPrefs->playTelemetryHudMode();
    const bool prevEnabled = deps_.uiPrefs->playTelemetryHudEnabled();
    deps_.uiPrefs->setPlayTelemetryHudMode(mode);
    if (deps_.uiPrefs->playTelemetryHudMode() != prevMode) { Q_EMIT playTelemetryHudModeChanged(); }
    if (deps_.uiPrefs->playTelemetryHudEnabled() != prevEnabled) {
        Q_EMIT playTelemetryHudEnabledChanged();
    }
}

bool SettingsViewModel::clipboardSyncEnabled() const {
    return deps_.uiPrefs != nullptr && deps_.uiPrefs->clipboardSyncEnabled();
}

void SettingsViewModel::setClipboardSyncEnabled(bool enabled) {
    if (deps_.uiPrefs == nullptr || deps_.uiPrefs->clipboardSyncEnabled() == enabled) { return; }
    deps_.uiPrefs->setClipboardSyncEnabled(enabled);
    Q_EMIT clipboardSyncChanged();
}

bool SettingsViewModel::steamInstalledLocally() const {
    return source::system::isSteamInstalledLocally();
}

QVariantMap SettingsViewModel::installSteamShortcut() {
    const auto res = source::system::installDishSteamShortcut();
    QVariantMap out;
    out.insert(QStringLiteral("ok"), res.ok);
    out.insert(QStringLiteral("alreadyPresent"), res.alreadyPresent);
    out.insert(QStringLiteral("profilesUpdated"), res.profilesUpdated);
    out.insert(QStringLiteral("detail"), res.detail);
    out.insert(QStringLiteral("sandboxRequired"),
               res.error == source::system::SteamShortcutError::SandboxPermissionRequired);
    return out;
}

QVariantList SettingsViewModel::licenses() const {
    return licenseRows(ui::loadBundledLicenseManifest());
}

QString SettingsViewModel::donateSponsorsUrl() const {
    return QStringLiteral("https://github.com/sponsors/TinkerNorth");
}

QString SettingsViewModel::donateKofiUrl() const {
    return QStringLiteral("https://ko-fi.com/tinkernorth");
}

QString SettingsViewModel::donateBmacUrl() const {
    return QStringLiteral("https://buymeacoffee.com/tinkernorth");
}

} // namespace dish::qml
