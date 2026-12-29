// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The command surface for running without a window: what a close means, the
// one-time notice that says so, the tray's actions on the way back, and the
// XDG Background portal status/autostart integration.
//
// Window visibility is published here rather than read from the shell, because
// the tray item and background portal status are derived from it and the shell
// is the only thing that knows.

#pragma once

#include "architecture/Observable.h"
#include "core/reducer/BackgroundMode.h"
#include "core/reducer/TrayPresentation.h"

#include <QObject>
#include <QString>

#include <functional>
#include <utility>

namespace dish::source {
class BackgroundPortal;
class BackgroundPreferenceStore;
class DesktopNotifier;
class TrayIcon;
} // namespace dish::source

namespace dish::composer {

// Localized copy callbacks injected from UI/DesktopShellCopy so composer/ stays
// 100% free of tr().
struct BackgroundCopy {
    std::function<QString()> autostartReason;
    std::function<QString(const reducer::TrayPresentation&)> portalStatus;
    std::function<std::pair<QString, QString>()> stillRunningNotice;
};

class BackgroundCoordinator : public QObject {
    Q_OBJECT
  public:
    BackgroundCoordinator(source::BackgroundPreferenceStore* prefs, source::TrayIcon* tray,
                          source::DesktopNotifier* notifier, QObject* parent = nullptr,
                          source::BackgroundPortal* portal = nullptr, BackgroundCopy copy = {});
    ~BackgroundCoordinator() override = default;

    // Decides, and announces the first hide. Not const: the notice is one-shot
    // and answering the question is what spends it.
    reducer::WindowCloseAction closeRequested();

    bool trayAvailable() const;
    bool trayWatcherPresent() const;
    bool startAtLogin() const;
    void setStartAtLogin(bool enabled);

    void setWindowVisible(bool visible);
    const arch::Observable<bool>& windowVisible() const { return windowVisible_; }

    void updateBackgroundStatus(const reducer::TrayPresentation& presentation);

  signals:
    void showWindowRequested(const QString& activationToken = QString());
    void openDiagnosticsRequested(const QString& activationToken = QString());
    void openSettingsRequested(const QString& activationToken = QString());
    void toggleMicRequested();
    void stopStreamingRequested();
    void stopScreenSoundRequested();
    void scanAgainRequested();
    void quitRequested(const QString& activationToken = QString());
    void trayAvailabilityChanged(bool available);

  private:
    void onAvailabilityChanged(bool available);
    void onRegistrationCompleted(bool available);
    void announce();

    source::BackgroundPreferenceStore* prefs_;
    source::TrayIcon* tray_;
    source::DesktopNotifier* notifier_;
    source::BackgroundPortal* portal_;
    BackgroundCopy copy_;
    arch::Observable<bool> windowVisible_{true};
};

} // namespace dish::composer
