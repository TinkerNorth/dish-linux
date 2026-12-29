// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/BackgroundCoordinator.h"

#include "source/notification/DesktopNotifier.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/system/BackgroundPortal.h"
#include "source/tray/TrayIcon.h"

namespace dish::composer {

BackgroundCoordinator::BackgroundCoordinator(source::BackgroundPreferenceStore* prefs,
                                             source::TrayIcon* tray,
                                             source::DesktopNotifier* notifier, QObject* parent,
                                             source::BackgroundPortal* portal, BackgroundCopy copy)
    : QObject(parent), prefs_(prefs), tray_(tray), notifier_(notifier), portal_(portal),
      copy_(std::move(copy)) {
    if (tray_ != nullptr) {
        QObject::connect(tray_, &source::TrayIcon::showWindowRequested, this,
                         &BackgroundCoordinator::showWindowRequested);
        QObject::connect(tray_, &source::TrayIcon::openDiagnosticsRequested, this,
                         &BackgroundCoordinator::openDiagnosticsRequested);
        QObject::connect(tray_, &source::TrayIcon::openSettingsRequested, this,
                         &BackgroundCoordinator::openSettingsRequested);
        QObject::connect(tray_, &source::TrayIcon::toggleMicRequested, this,
                         &BackgroundCoordinator::toggleMicRequested);
        QObject::connect(tray_, &source::TrayIcon::stopStreamingRequested, this,
                         &BackgroundCoordinator::stopStreamingRequested);
        QObject::connect(tray_, &source::TrayIcon::stopScreenSoundRequested, this,
                         &BackgroundCoordinator::stopScreenSoundRequested);
        QObject::connect(tray_, &source::TrayIcon::scanAgainRequested, this,
                         &BackgroundCoordinator::scanAgainRequested);
        QObject::connect(tray_, &source::TrayIcon::quitRequested, this,
                         &BackgroundCoordinator::quitRequested);
        QObject::connect(tray_, &source::TrayIcon::availabilityChanged, this,
                         &BackgroundCoordinator::onAvailabilityChanged);
        QObject::connect(tray_, &source::TrayIcon::registrationCompleted, this,
                         &BackgroundCoordinator::onRegistrationCompleted);
    }
    if (notifier_ != nullptr) {
        QObject::connect(notifier_, &source::DesktopNotifier::showWindowRequested, this,
                         &BackgroundCoordinator::showWindowRequested);
    }
    if (portal_ != nullptr) {
        QObject::connect(portal_, &source::BackgroundPortal::autostartResolved, this,
                         [this](bool enabled) {
                             if (prefs_ != nullptr) { prefs_->setStartAtLogin(enabled); }
                         });
    }
}

bool BackgroundCoordinator::trayAvailable() const {
    return tray_ != nullptr && tray_->isAvailable();
}

bool BackgroundCoordinator::trayWatcherPresent() const {
    return tray_ != nullptr && tray_->isWatcherPresent();
}

bool BackgroundCoordinator::startAtLogin() const {
    return prefs_ != nullptr && prefs_->startAtLogin();
}

void BackgroundCoordinator::setStartAtLogin(bool enabled) {
    if (prefs_ != nullptr) { prefs_->setStartAtLogin(enabled); }
    if (portal_ != nullptr) {
        const QString reason = copy_.autostartReason ? copy_.autostartReason()
                                                     : QStringLiteral("background_autostart");
        portal_->requestAutostart(enabled, reason);
    }
}

reducer::WindowCloseAction BackgroundCoordinator::closeRequested() {
    const bool enabled = prefs_ != nullptr && prefs_->runInBackground();
    const auto action = reducer::decideWindowCloseAction(enabled, trayAvailable());
    const bool announced = prefs_ != nullptr && prefs_->noticeShown();
    if (reducer::shouldAnnounceBackground(action, announced)) {
        announce();
        if (prefs_ != nullptr) { prefs_->setNoticeShown(true); }
    }
    return action;
}

void BackgroundCoordinator::setWindowVisible(bool visible) { windowVisible_.set(visible); }

void BackgroundCoordinator::updateBackgroundStatus(const reducer::TrayPresentation& presentation) {
    if (portal_ == nullptr) { return; }
    if (presentation.windowVisible) {
        portal_->clearStatus();
        return;
    }
    if (copy_.portalStatus) {
        portal_->setStatus(copy_.portalStatus(presentation));
        return;
    }
    if (presentation.activity == reducer::TrayActivity::Streaming) {
        portal_->setStatus(QStringLiteral("streaming:%1").arg(presentation.streamingSlots));
        return;
    }
    if (!presentation.soundAlonePcName.empty()) {
        portal_->setStatus(
            QStringLiteral("sound:%1").arg(QString::fromStdString(presentation.soundAlonePcName)));
        return;
    }
    if (presentation.onlinePcs > 0) {
        portal_->setStatus(QStringLiteral("online:%1").arg(presentation.onlinePcs));
        return;
    }
    portal_->setStatus(QStringLiteral("background"));
}

// A panel that dies while the window is hidden would otherwise leave a running
// Dish with nothing to click, so the window comes back instead.
void BackgroundCoordinator::onAvailabilityChanged(bool available) {
    emit trayAvailabilityChanged(available);
    if (!available && !windowVisible_.value()) { emit showWindowRequested(QString()); }
}

// A --background launch whose initial SNI registration failed never transitioned
// available true -> false; rescue it here so Dish is never stranded windowless.
void BackgroundCoordinator::onRegistrationCompleted(bool available) {
    if (!available && !windowVisible_.value()) { emit showWindowRequested(QString()); }
}

// Composed here rather than in QML because by now there is no window left to
// read it in.
void BackgroundCoordinator::announce() {
    if (notifier_ == nullptr) { return; }
    if (copy_.stillRunningNotice) {
        const auto [summary, body] = copy_.stillRunningNotice();
        notifier_->notify(summary, body);
        return;
    }
    notifier_->notify(QStringLiteral("background"), QStringLiteral("tray"));
}

} // namespace dish::composer
