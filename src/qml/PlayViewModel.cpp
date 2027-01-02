// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewModel.h"

#include "UI/Theme.h"
#include "core/screen/ScreenDecisions.h"
#include "qml/MultiStreamMaps.h"
#include "qml/PlayViewMaps.h"
#include "qml/StreamSettingsMaps.h"
#include "source/notification/DishNotifications.h"
#include "source/screen/WaylandVideoHints.h"

#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QWindow>

#include <algorithm>
#include <cstdint>
#include <utility>

namespace dish::qml {

PlayViewModel::PlayViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)), telemetry_(deps_.controller, this), overlay_(this),
      input_(deps_.controller != nullptr ? &deps_.controller->input() : nullptr,
             deps_.onOwnershipChanged, this) {
    QObject::connect(&overlay_, &PlayOverlayController::overlayStackChanged, this, [this] {
        if (deps_.onOwnershipChanged) { deps_.onOwnershipChanged(); }
    });
    if (deps_.controller == nullptr) { return; }
    auto* c = deps_.controller;
    QObject::connect(c, &composer::MultiStreamController::bindingsMade, this,
                     &PlayViewModel::onBindingsMade);
    QObject::connect(c, &composer::MultiStreamController::soundEndedNotice, this,
                     &PlayViewModel::onSoundEndedNotice);
    QObject::connect(c, &composer::MultiStreamController::castTargetUnavailable, this,
                     &PlayViewModel::onCastTargetUnavailable);
    QObject::connect(c, &composer::MultiStreamController::multiStreamErrorOccurred, this,
                     &PlayViewModel::onMultiStreamError);
    QObject::connect(c, &composer::MultiStreamController::hostSleepCompleted, this,
                     &PlayViewModel::onHostSleepCompleted);
    QObject::connect(c, &composer::MultiStreamController::wakeTimedOut, this,
                     &PlayViewModel::onWakeTimedOut);
    QObject::connect(c, &composer::MultiStreamController::adminStoppedStream, this,
                     &PlayViewModel::onAdminStoppedStream);
    QObject::connect(c, &composer::MultiStreamController::raisePlayWindowRequested, this,
                     &PlayViewModel::raisePlayWindowRequested);
    QObject::connect(c, &composer::MultiStreamController::stateChanged, this, [this, c] {
        const bool open = c->playSurfaceOpen();
        if (!open) {
            input_.releaseIfLocked();
            if (overlay_.chromeInteractive()) { overlay_.dismissAll(/*focusVideo=*/false); }
        }
        if (deps_.onOwnershipChanged) { deps_.onOwnershipChanged(); }
        Q_EMIT screenStateChanged();
    });
}

PlayViewModel::PlayViewModel(composer::MultiStreamController* controller,
                             source::DishNotifications* notifications, QObject* parent)
    : PlayViewModel(Deps{controller, notifications, nullptr, {}, {}, {}, {}}, parent) {}

QVariantList PlayViewModel::playCards() const { return projectPlayCards(deps_.controller); }

QVariantList PlayViewModel::activeCastSessions() const {
    if (deps_.controller == nullptr) { return {}; }
    return projectActiveCastSessions(deps_.controller->knownPcViews());
}

bool PlayViewModel::playSurfaceOpen() const {
    if (testWindowState_.has_value()) {
        return testWindowState_->value(QStringLiteral("open")).toBool();
    }
    return deps_.controller != nullptr && deps_.controller->playSurfaceOpen();
}

bool PlayViewModel::hasActiveScreenOrSound() const {
    if (testWindowState_.has_value()) {
        return testWindowState_->value(QStringLiteral("open")).toBool();
    }
    return deps_.controller != nullptr && deps_.controller->hasActiveScreenOrSound();
}

QVariantMap PlayViewModel::playWindowState() const {
    if (testWindowState_.has_value()) { return *testWindowState_; }
    if (deps_.controller == nullptr) { return QVariantMap{{QStringLiteral("open"), false}}; }
    const auto v = deps_.controller->activePlayView();
    if (!v.open) { return QVariantMap{{QStringLiteral("open"), false}}; }
    const QVariantList switchApps = !v.reconnecting ? allAppsFor(v.connectionId) : QVariantList{};
    return projectPlayWindowState(v, formatPlaySurfaceStats(deps_.controller), switchApps);
}

QVariantMap PlayViewModel::playTelemetryState() const {
    if (deps_.controller == nullptr) { return telemetry_.state(); }
    return projectPlayTelemetryState(deps_.controller->activePlayView());
}

QString PlayViewModel::playSurfaceTitle() const {
    return deps_.controller != nullptr ? formatPlaySurfaceTitle(deps_.controller->activePlayView())
                                       : QString();
}

QString PlayViewModel::playSurfaceStatus() const {
    return deps_.controller != nullptr ? formatPlaySurfaceStatus(deps_.controller->activePlayView())
                                       : QString();
}

QString PlayViewModel::playSurfaceStats() const { return formatPlaySurfaceStats(deps_.controller); }

QVariantList PlayViewModel::allAppsFor(const QString& connectionId) const {
    if (deps_.controller == nullptr || connectionId.isEmpty()) { return {}; }
    return projectLibraryApps(deps_.controller->sortedAppsFor(connectionId));
}

QVariantMap PlayViewModel::hostStreamCapabilitiesFor(const QString& connectionId) const {
    if (deps_.controller == nullptr) {
        return QVariantMap{{QStringLiteral("known"), false},
                           {QStringLiteral("liveReconfigureSupported"), true}};
    }
    return hostStreamCapabilitiesToMap(
        deps_.controller->settings().hostStreamCapabilitiesFor(connectionId));
}

QString PlayViewModel::resolvedAutoDisplaySummary() const {
    const auto probe = deps_.controller != nullptr
                           ? deps_.controller->settings().currentDisplayProbe()
                           : dish::screen::DisplayProbeSnapshot{};
    return formatResolvedAutoDisplaySummary(probe);
}

bool PlayViewModel::singleWindowPlay() const {
    return deps_.isSingleWindowPlay && deps_.isSingleWindowPlay();
}

int PlayViewModel::playWindowWidth() const {
    return deps_.uiPrefs != nullptr ? deps_.uiPrefs->playWindowWidth() : 1280;
}

int PlayViewModel::playWindowHeight() const {
    return deps_.uiPrefs != nullptr ? deps_.uiPrefs->playWindowHeight() : 720;
}

bool PlayViewModel::supportsMultiStream(const QString& connectionId) const {
    if (const auto it = testMultiStreamStates_.constFind(connectionId);
        it != testMultiStreamStates_.constEnd()) {
        return it->value(QStringLiteral("supported")).toBool();
    }
    return deps_.controller != nullptr && deps_.controller->supportsMultiStream(connectionId);
}

void PlayViewModel::refreshMultiStreamState(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->refreshMultiStreamState(connectionId); }
}

QVariantMap PlayViewModel::multiStreamStateFor(const QString& connectionId) const {
    if (const auto it = testMultiStreamStates_.constFind(connectionId);
        it != testMultiStreamStates_.constEnd()) {
        return it.value();
    }
    const bool supported =
        deps_.controller != nullptr && deps_.controller->supportsMultiStream(connectionId);
    const auto optPc =
        deps_.controller != nullptr ? deps_.controller->pcViewFor(connectionId) : std::nullopt;
    return projectMultiStreamState(supported, optPc);
}

void PlayViewModel::joinExistingStream(const QString& connectionId, const QString& streamId) {
    if (deps_.controller != nullptr) {
        deps_.controller->joinExistingStream(connectionId, streamId);
    }
}

void PlayViewModel::createVirtualStream(const QString& connectionId, const QString& appId) {
    if (deps_.controller != nullptr) { deps_.controller->createVirtualStream(connectionId, appId); }
}

void PlayViewModel::createStreamOnPhysicalDisplay(const QString& connectionId,
                                                  const QString& displayId, const QString& appId) {
    if (deps_.controller != nullptr) {
        deps_.controller->createStreamOnPhysicalDisplay(connectionId, displayId, appId);
    }
}

void PlayViewModel::takeOverStream(const QString& connectionId, const QString& streamId,
                                   const QString& appId) {
    if (deps_.controller != nullptr) {
        deps_.controller->takeOverStream(connectionId, streamId, appId);
    }
}

void PlayViewModel::leaveMultiStream(const QString& connectionId, bool stopApp) {
    if (testLeaveStreamHook_) { testLeaveStreamHook_(connectionId, stopApp); }
    if (deps_.controller != nullptr) { deps_.controller->leaveMultiStream(connectionId, stopApp); }
}

void PlayViewModel::setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                                         const QString& targetDeviceId, const QString& policy) {
    if (deps_.controller != nullptr) {
        deps_.controller->setStreamInputPolicy(connectionId, streamId, targetDeviceId, policy);
    }
}

void PlayViewModel::setRosterPanicMute(const QString& connectionId, bool muted) {
    if (deps_.controller != nullptr) { deps_.controller->setRosterPanicMute(connectionId, muted); }
}

void PlayViewModel::setCastOverlay(const QString& connectionId, const QString& mode) {
    if (deps_.controller != nullptr) { deps_.controller->setCastOverlay(connectionId, mode); }
}

QVariantMap PlayViewModel::screenSectionFor(const QString& connectionId) const {
    if (deps_.isSatellitePaired && !deps_.isSatellitePaired(connectionId)) {
        return QVariantMap{{QStringLiteral("visible"), false}};
    }
    return projectScreenSection(deps_.controller, connectionId);
}

QString PlayViewModel::screenCastTvName(const QString& connectionId) const {
    return deps_.controller != nullptr ? deps_.controller->castTvNameFor(connectionId) : QString();
}

bool PlayViewModel::screenCastSentBySelf(const QString& connectionId) const {
    return deps_.controller != nullptr && deps_.controller->castSentBySelfFor(connectionId);
}

void PlayViewModel::playScreenApp(const QString& connectionId, const QString& appId) {
    if (deps_.controller != nullptr) { deps_.controller->playApp(connectionId, appId); }
}

void PlayViewModel::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                     const QString& appName) {
    if (deps_.controller != nullptr) {
        deps_.controller->playMoonlightApp(hostUuid, appId, appName);
    }
}

void PlayViewModel::showScreenHere(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->showScreenHere(connectionId); }
}

void PlayViewModel::showScreenOn(const QString& connectionId, const QString& target) {
    if (deps_.controller != nullptr) { deps_.controller->showScreenOn(connectionId, target); }
}

void PlayViewModel::stopScreen(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->stopScreen(connectionId); }
}

void PlayViewModel::toggleSoundHere(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->toggleSoundHere(connectionId); }
}

void PlayViewModel::setScreenSoundRoute(const QString& connectionId, const QString& route) {
    if (deps_.controller != nullptr) { deps_.controller->setSoundRoute(connectionId, route); }
}

void PlayViewModel::setScreenSoundLocalMuted(const QString& connectionId, bool muted) {
    if (deps_.controller != nullptr) { deps_.controller->setLocalSoundMuted(connectionId, muted); }
}

void PlayViewModel::closeScreenApp(const QString& connectionId, const QString& appId) {
    if (testCloseHook_) { testCloseHook_(connectionId, appId, false); }
    if (deps_.controller != nullptr) { deps_.controller->closeApp(connectionId, appId); }
}

void PlayViewModel::forceCloseScreenApp(const QString& connectionId, const QString& appId) {
    if (testCloseHook_) { testCloseHook_(connectionId, appId, true); }
    if (deps_.controller != nullptr) { deps_.controller->forceCloseApp(connectionId, appId); }
}

void PlayViewModel::dismissStillRunningBanner(const QString& connectionId) {
    if (testWindowState_.has_value()) {
        testWindowState_->insert(QStringLiteral("appStillRunning"), false);
        testWindowState_->insert(QStringLiteral("stillRunningTransient"), false);
        Q_EMIT screenStateChanged();
    }
    if (deps_.controller != nullptr) { deps_.controller->dismissStillRunningBanner(connectionId); }
}

void PlayViewModel::refreshScreenTargets(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->refreshTargets(connectionId); }
}

void PlayViewModel::leavePlaySurface() {
    if (testLeaveStreamHook_) { testLeaveStreamHook_(QString(), false); }
    if (testWindowState_.has_value()) {
        testWindowState_->insert(QStringLiteral("open"), false);
        overlay_.dismissAll(/*focusVideo=*/false);
        Q_EMIT screenStateChanged();
    }
    if (deps_.controller != nullptr) { deps_.controller->leavePlaySurface(); }
}

void PlayViewModel::setPlaySurfaceVisible(bool visible) {
    if (deps_.onPlaySurfaceVisibleChanged) { deps_.onPlaySurfaceVisibleChanged(visible); }
    if (deps_.controller != nullptr) { deps_.controller->setPlaySurfaceVisible(visible); }
}

void PlayViewModel::cancelPendingPlay(const QString& connectionId) {
    if (deps_.controller != nullptr) { deps_.controller->cancelPendingPlay(connectionId); }
}

void PlayViewModel::raisePlayWindow() {
    if (playSurfaceOpen()) { Q_EMIT raisePlayWindowRequested(); }
}

void PlayViewModel::setActivePlayWindow(QWindow* window) {
    if (window == nullptr || deps_.controller == nullptr) { return; }
    deps_.controller->settings().setActivePlayScreen(window->screen());
    if (trackedPlayWindow_.data() == window && playWindowScreenConn_) { return; }
    if (playWindowScreenConn_) {
        QObject::disconnect(playWindowScreenConn_);
        playWindowScreenConn_ = {};
    }
    trackedPlayWindow_ = window;
    playWindowScreenConn_ =
        QObject::connect(window, &QWindow::screenChanged, this, [this](QScreen* newScreen) {
            if (deps_.controller != nullptr) {
                deps_.controller->settings().setActivePlayScreen(newScreen);
            }
        });
}

void PlayViewModel::preparePlayWindowFormat(QObject* windowObj, bool hdrRequested) {
    auto* window = qobject_cast<QWindow*>(windowObj);
    if (window == nullptr) { return; }
    setActivePlayWindow(window);
    const QScreen* screen =
        window->screen() != nullptr ? window->screen() : QGuiApplication::primaryScreen();
    const auto displayColor = source::screen::probeDisplayColorForScreen(screen);

    dish::screen::StreamQuickSettings effective{};
    source::screen::Hdr10MasteringMeta meta{};
    bool playOpen = false;
    if (deps_.controller != nullptr) {
        playOpen = deps_.controller->playSurfaceOpen();
        const auto ws = playWindowState();
        const QString pcId = ws.value(QStringLiteral("pcId")).toString();
        const QString appId = ws.value(QStringLiteral("appId")).toString();
        effective = deps_.controller->settings()
                        .resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true)
                        .effective;
        const int maxLum = ws.value(QStringLiteral("hdrMaxLuminanceNits")).toInt(0);
        if (maxLum > 0) {
            meta.maxLuminanceNits = static_cast<std::uint16_t>(std::clamp(maxLum, 100, 10000));
        } else if (displayColor.maxLuminanceNits > 0) {
            meta.maxLuminanceNits =
                static_cast<std::uint16_t>(std::clamp(displayColor.maxLuminanceNits, 100, 10000));
        }
        const int minLum = ws.value(QStringLiteral("hdrMinLuminanceTenThousandths")).toInt(0);
        if (minLum > 0) {
            meta.minLuminanceTenThousandths =
                static_cast<std::uint16_t>(std::clamp(minLum, 1, 65535));
        }
        const int maxCll = ws.value(QStringLiteral("hdrMaxCll")).toInt(0);
        if (maxCll > 0) { meta.maxCll = static_cast<std::uint16_t>(std::clamp(maxCll, 1, 10000)); }
        const int maxFall = ws.value(QStringLiteral("hdrMaxFall")).toInt(0);
        if (maxFall > 0) {
            meta.maxFall = static_cast<std::uint16_t>(std::clamp(maxFall, 1, 10000));
        }
    }
    const bool allowTearing =
        playOpen && effective.pacing == dish::screen::FramePacingMode::LowestLatency;
    const bool wantHdr = hdrRequested && effective.hdr != dish::screen::HdrPreference::Off &&
                         (displayColor.hdr10 || effective.hdr == dish::screen::HdrPreference::On);
    source::screen::applyPlayWindowHints(window, wantHdr, allowTearing, meta);
}

void PlayViewModel::setPlayWindowIdleInhibit(QObject* windowObj, bool inhibit) {
    source::screen::setPlaySurfaceIdleInhibit(qobject_cast<QWindow*>(windowObj), inhibit);
}

QVariantMap PlayViewModel::clampedPlayWindowSize(int availableWidth, int availableHeight) const {
    const ui::WindowSize sz = ui::clampedPlayWindowSize(playWindowWidth(), playWindowHeight(),
                                                        availableWidth, availableHeight);
    return QVariantMap{{QStringLiteral("width"), sz.width}, {QStringLiteral("height"), sz.height}};
}

void PlayViewModel::savePlayWindowSize(int width, int height) {
    if (deps_.uiPrefs != nullptr) { deps_.uiPrefs->setPlayWindowSize(width, height); }
}

QString PlayViewModel::resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                               bool isFullScreen) const {
    switch (dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen)) {
    case dish::screen::PlayEscapeAction::CloseDialog:
        return QStringLiteral("closeDialog");
    case dish::screen::PlayEscapeAction::DismissOverlay:
        return QStringLiteral("dismissOverlay");
    case dish::screen::PlayEscapeAction::ExitFullScreen:
        return QStringLiteral("exitFullScreen");
    case dish::screen::PlayEscapeAction::SummonOverlay:
        return QStringLiteral("summonOverlay");
    }
    return QStringLiteral("summonOverlay");
}

void PlayViewModel::setPlayOverlayOpen(bool open) {
    if (open) {
        overlay_.summonOverlay();
    } else if (overlay_.chromeInteractive()) {
        overlay_.dismissAll(/*focusVideo=*/false);
    }
    if (deps_.onOwnershipChanged) { deps_.onOwnershipChanged(); }
}

void PlayViewModel::setActivePlayWindow(QObject* windowObj) {
    setActivePlayWindow(qobject_cast<QWindow*>(windowObj));
}

void PlayViewModel::setTestPlayWindowState(const QVariantMap& state) {
    testWindowState_ = state;
    telemetry_.applySnapshot(state);
    Q_EMIT screenStateChanged();
}

void PlayViewModel::setTestMultiStreamState(const QString& connectionId, const QVariantMap& state) {
    testMultiStreamStates_.insert(connectionId, state);
    Q_EMIT screenStateChanged();
}

void PlayViewModel::setTestCloseAppCounter(
    std::function<void(const QString&, const QString&, bool)> hook) {
    testCloseHook_ = std::move(hook);
}

void PlayViewModel::setTestLeaveStreamHook(std::function<void(const QString&, bool)> hook) {
    testLeaveStreamHook_ = std::move(hook);
}

void PlayViewModel::clearTestOverrides() {
    testWindowState_.reset();
    testMultiStreamStates_.clear();
    testCloseHook_ = {};
    testLeaveStreamHook_ = {};
    overlay_.dismissAll(/*focusVideo=*/false);
    input_.clearTestOverrides();
    telemetry_.reset();
    Q_EMIT screenStateChanged();
}

void PlayViewModel::onBindingsMade(const QString&, const QString& pcName,
                                   const std::vector<composer::BoundPadRecord>& boundPads) {
    if (deps_.notifications == nullptr || boundPads.empty()) { return; }
    const QString message =
        boundPads.size() == 1U
            ? tr("%1 bound to %2").arg(boundPads[0].name, pcName)
            : tr("%n controller(s) bound to %1", "", static_cast<int>(boundPads.size()))
                  .arg(pcName);
    std::vector<QString> ids;
    ids.reserve(boundPads.size());
    for (const auto& p : boundPads) { ids.push_back(p.slotId); }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.bindingsMade");
    n.severity = models::DishNotification::Severity::Info;
    n.message = message;
    n.actionLabel = tr("Undo");
    deps_.notifications->postActionable(
        std::move(n), [self = QPointer<PlayViewModel>(this), ids = std::move(ids)] {
            auto* const s = self.data();
            if (s != nullptr && s->deps_.controller != nullptr) {
                s->deps_.controller->unbindPads(ids);
            }
        });
}

void PlayViewModel::onSoundEndedNotice(dish::screen::SoundEndNotice notice) {
    if (deps_.notifications == nullptr || notice == dish::screen::SoundEndNotice::None) { return; }
    QString text;
    switch (notice) {
    case dish::screen::SoundEndNotice::None:
        return;
    case dish::screen::SoundEndNotice::TakenOver:
        text = tr("Another device took the sound");
        break;
    case dish::screen::SoundEndNotice::CouldNotPlay:
        text = tr("Couldn’t play the sound");
        break;
    case dish::screen::SoundEndNotice::ConnectionLost:
        text = tr("Sound connection lost");
        break;
    case dish::screen::SoundEndNotice::Stopped:
        text = tr("Sound stopped");
        break;
    }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.soundEnded");
    n.severity = models::DishNotification::Severity::Info;
    n.message = std::move(text);
    deps_.notifications->post(std::move(n));
}

void PlayViewModel::onCastTargetUnavailable(const QString& targetName) {
    if (deps_.notifications == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.castUnavailable");
    n.severity = models::DishNotification::Severity::Warn;
    n.message = !targetName.isEmpty() ? tr("%1 is no longer available.").arg(targetName)
                                      : tr("That TV is no longer available.");
    deps_.notifications->post(std::move(n));
}

void PlayViewModel::onMultiStreamError(const QString&, reducer::MultiStreamErrorKind kind,
                                       const QString&, const QString& installedVersion,
                                       const QString& bundledVersion) {
    if (deps_.notifications == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.multiStreamError");
    n.severity = models::DishNotification::Severity::Warn;
    switch (kind) {
    case reducer::MultiStreamErrorKind::ScreenNotGranted:
        n.message = tr("Turn on “Allow screen and sound” in Satellite on the PC.");
        break;
    case reducer::MultiStreamErrorKind::TakeoverRequiresAdmin:
        n.message = tr("Only an admin device can take over another viewer’s screen.");
        break;
    case reducer::MultiStreamErrorKind::Forbidden:
        n.message = tr("This action requires admin permission on the PC.");
        break;
    case reducer::MultiStreamErrorKind::VirtualDisplayLimitReached:
        n.message = tr("All virtual displays on this PC are in use.");
        break;
    case reducer::MultiStreamErrorKind::SessionStartedByOther:
        n.message = tr("Another viewer started a session on this PC.");
        break;
    case reducer::MultiStreamErrorKind::VirtualDisplayDriverOutdated:
        n.message = (!installedVersion.isEmpty() && !bundledVersion.isEmpty())
                        ? tr("Virtual display driver on this PC needs an update (%1 to %2).")
                              .arg(installedVersion, bundledVersion)
                        : tr("Virtual display driver on this PC needs an update.");
        break;
    case reducer::MultiStreamErrorKind::VirtualDisplayDriverUnavailable:
        n.message = tr("Virtual display driver is not available on this PC.");
        break;
    case reducer::MultiStreamErrorKind::EncoderCapacityExhausted:
        n.message = tr("The PC’s video encoder is at capacity.");
        break;
    case reducer::MultiStreamErrorKind::StreamLimitReached:
        n.message = tr("Maximum number of streams reached on this PC.");
        break;
    case reducer::MultiStreamErrorKind::CastLimitReached:
        n.message = tr("Maximum number of TV casts reached on this PC.");
        break;
    case reducer::MultiStreamErrorKind::None:
    case reducer::MultiStreamErrorKind::Unknown:
        n.message = tr("Couldn’t start the screen session.");
        break;
    }
    deps_.notifications->post(std::move(n));
}

void PlayViewModel::onHostSleepCompleted(const QString&, composer::HostSleepOutcome outcome) {
    if (deps_.notifications == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("host.sleep");
    switch (outcome) {
    case composer::HostSleepOutcome::Succeeded:
        n.severity = models::DishNotification::Severity::Info;
        n.message = tr("Putting the PC to sleep.");
        break;
    case composer::HostSleepOutcome::ForbiddenOnHost:
        n.severity = models::DishNotification::Severity::Warn;
        n.message = tr("Allow remote sleep in Satellite on the PC first.");
        break;
    case composer::HostSleepOutcome::Failed:
        n.severity = models::DishNotification::Severity::Error;
        n.message = tr("Couldn’t put the PC to sleep.");
        break;
    }
    deps_.notifications->post(std::move(n));
}

void PlayViewModel::onWakeTimedOut(const QString& connectionId, const QString& pcName) {
    if (deps_.notifications == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("host.wakeTimedOut");
    n.severity = models::DishNotification::Severity::Warn;
    n.message = tr("%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network settings.")
                    .arg(pcName.isEmpty() ? connectionId : pcName);
    n.actionLabel = tr("Try again");
    deps_.notifications->postActionable(std::move(n), [self = QPointer<PlayViewModel>(this),
                                                       connectionId] {
        if (auto* const s = self.data(); s != nullptr && s->deps_.controller != nullptr) {
            s->deps_.controller->power().wakePc(connectionId);
        }
    });
}

void PlayViewModel::onAdminStoppedStream(const QString&, const QString& pcName) {
    if (deps_.notifications == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.adminStopped");
    n.severity = models::DishNotification::Severity::Warn;
    n.message = !pcName.isEmpty() ? tr("Stopped on %1.").arg(pcName) : tr("Stopped on PC.");
    deps_.notifications->post(std::move(n));
}

} // namespace dish::qml
