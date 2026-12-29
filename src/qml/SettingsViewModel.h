// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for appearance, crash reporting, background/tray,
// keep-awake, device identity, telemetry HUD, clipboard sync, Steam shortcut,
// and license/donate links, exposed at `App.settings`.

#pragma once

#include "architecture/Observable.h"
#include "composer/WakeStateComposer.h"
#include "core/reducer/KeepAwake.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/KeepAwakePreferenceStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

namespace dish::composer {
class BackgroundCoordinator;
} // namespace dish::composer

namespace dish::qml {

class SettingsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)
    Q_PROPERTY(bool hasCrashReport READ hasCrashReport NOTIFY crashReportChanged)
    Q_PROPERTY(bool runningInFlatpak READ runningInFlatpak CONSTANT)
    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY startAtLoginChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool trayWatcherPresent READ trayWatcherPresent NOTIFY trayAvailableChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QString defaultDeviceName READ defaultDeviceName CONSTANT)
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY keepAwakeReachChanged)
    Q_PROPERTY(bool keepAwakeLid READ keepAwakeLid NOTIFY keepAwakeReachChanged)
    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)
    Q_PROPERTY(bool keepAwakeWithLidClosed READ keepAwakeWithLidClosed WRITE
                   setKeepAwakeWithLidClosed NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(bool playTelemetryHudEnabled READ playTelemetryHudEnabled WRITE
                   setPlayTelemetryHudEnabled NOTIFY playTelemetryHudEnabledChanged)
    Q_PROPERTY(QString playTelemetryHudMode READ playTelemetryHudMode WRITE setPlayTelemetryHudMode
                   NOTIFY playTelemetryHudModeChanged)
    Q_PROPERTY(bool clipboardSyncEnabled READ clipboardSyncEnabled WRITE setClipboardSyncEnabled
                   NOTIFY clipboardSyncChanged)
    Q_PROPERTY(bool steamInstalledLocally READ steamInstalledLocally CONSTANT)
    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

  public:
    using ThemeAppliedSink = std::function<void(bool dark)>;

    struct Deps {
        source::ThemePreferenceStore* themeStore = nullptr;
        source::CrashReportingStore* crashStore = nullptr;
        source::BackgroundPreferenceStore* backgroundStore = nullptr;
        composer::BackgroundCoordinator* background = nullptr;
        source::KeepAwakePreferenceStore* keepAwakeStore = nullptr;
        const arch::Observable<composer::WakeState>* wakeState = nullptr;
        source::UiPreferenceStore* uiPrefs = nullptr;
        std::function<void(const QString&)> onDeviceNameChanged;
        std::function<void()> onWakeReachChanged;
    };

    explicit SettingsViewModel(Deps deps, QObject* parent = nullptr);
    ~SettingsViewModel() override = default;

    SettingsViewModel(const SettingsViewModel&) = delete;
    SettingsViewModel& operator=(const SettingsViewModel&) = delete;

    void setThemeAppliedSink(ThemeAppliedSink sink) { themeAppliedSink_ = std::move(sink); }

    int themeMode() const;
    Q_INVOKABLE void setThemeMode(int mode);
    bool crashReportingEnabled() const;
    bool hasCrashReport() const;
    Q_INVOKABLE void setCrashReportingEnabled(bool enabled);
    Q_INVOKABLE QString crashReportText() const;
    Q_INVOKABLE void copyCrashReport() const;
    Q_INVOKABLE void openCrashIssue() const;
    Q_INVOKABLE void discardCrashReport();

    bool runningInFlatpak() const;
    bool runInBackground() const;
    Q_INVOKABLE void setRunInBackground(bool enabled);
    bool startAtLogin() const;
    Q_INVOKABLE void setStartAtLogin(bool enabled);
    bool trayAvailable() const;
    bool trayWatcherPresent() const;

    QString deviceName() const;
    QString defaultDeviceName() const;
    Q_INVOKABLE void setDeviceName(const QString& name);

    QString keepAwakeReach() const { return keepAwakeReach_; }
    bool keepAwakeLid() const noexcept { return keepAwakeLid_; }
    int keepAwakeMode() const;
    Q_INVOKABLE void setKeepAwakeMode(int mode);
    int keepAwakeTimeoutMinutes() const;
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int minutes);
    bool keepDisplayAwake() const;
    Q_INVOKABLE void setKeepDisplayAwake(bool enabled);
    bool keepAwakeWithLidClosed() const;
    Q_INVOKABLE void setKeepAwakeWithLidClosed(bool enabled);

    bool playTelemetryHudEnabled() const;
    void setPlayTelemetryHudEnabled(bool enabled);
    QString playTelemetryHudMode() const;
    Q_INVOKABLE void setPlayTelemetryHudMode(const QString& mode);

    bool clipboardSyncEnabled() const;
    Q_INVOKABLE void setClipboardSyncEnabled(bool enabled);

    bool steamInstalledLocally() const;
    Q_INVOKABLE QVariantMap installSteamShortcut();
    Q_INVOKABLE QVariantList licenses() const;

    QString donateSponsorsUrl() const;
    QString donateKofiUrl() const;
    QString donateBmacUrl() const;

  Q_SIGNALS:
    void themeModeChanged();
    void crashReportingChanged();
    void crashReportChanged();
    void runInBackgroundChanged();
    void startAtLoginChanged();
    void trayAvailableChanged();
    void deviceNameChanged();
    void keepAwakePrefsChanged();
    void keepAwakeReachChanged();
    void playTelemetryHudEnabledChanged();
    void playTelemetryHudModeChanged();
    void clipboardSyncChanged();

  private:
    void onWakeState(const composer::WakeState& wake);

    Deps deps_;
    ThemeAppliedSink themeAppliedSink_;
    QString keepAwakeReach_ = QStringLiteral("off");
    bool keepAwakeLid_ = false;
    arch::Observable<source::ThemeMode>::Subscription themeSub_;
    arch::Observable<bool>::Subscription crashSub_;
    arch::Observable<source::BackgroundPreferences>::Subscription backgroundSub_;
    arch::Observable<composer::WakeState>::Subscription keepAwakeSub_;
    arch::Observable<reducer::KeepAwakePreferences>::Subscription keepAwakePrefsSub_;
};

} // namespace dish::qml
