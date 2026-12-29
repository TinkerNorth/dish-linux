// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayUiController.h"

#include "core/model/Protocol.h"
#include "core/screen/ScreenDecisions.h"
#include "source/notification/DishNotifications.h"

#include <algorithm>
#include <utility>

namespace dish::qml {

namespace {

QString subDrawerToken(reducer::PlaySubDrawerKind drawer) {
    switch (drawer) {
    case reducer::PlaySubDrawerKind::VideoStream:
        return QStringLiteral("videoStream");
    case reducer::PlaySubDrawerKind::AudioStream:
        return QStringLiteral("audioStream");
    case reducer::PlaySubDrawerKind::Roster:
        return QStringLiteral("roster");
    case reducer::PlaySubDrawerKind::Destination:
        return QStringLiteral("destination");
    case reducer::PlaySubDrawerKind::VirtualKeyboard:
        return QStringLiteral("virtualKeyboard");
    case reducer::PlaySubDrawerKind::None:
        break;
    }
    return QStringLiteral("none");
}

reducer::PlaySubDrawerKind parseSubDrawerToken(const QString& token) {
    if (token == QLatin1String("videoStream") || token == QLatin1String("quickSettings")) {
        return reducer::PlaySubDrawerKind::VideoStream;
    }
    if (token == QLatin1String("audioStream")) { return reducer::PlaySubDrawerKind::AudioStream; }
    if (token == QLatin1String("roster")) { return reducer::PlaySubDrawerKind::Roster; }
    if (token == QLatin1String("destination")) { return reducer::PlaySubDrawerKind::Destination; }
    if (token == QLatin1String("virtualKeyboard") || token == QLatin1String("osk")) {
        return reducer::PlaySubDrawerKind::VirtualKeyboard;
    }
    return reducer::PlaySubDrawerKind::None;
}

QString confirmToken(reducer::PlayConfirmKind confirm) {
    switch (confirm) {
    case reducer::PlayConfirmKind::CloseApp:
        return QStringLiteral("closeApp");
    case reducer::PlayConfirmKind::ForceClose:
        return QStringLiteral("forceClose");
    case reducer::PlayConfirmKind::None:
        break;
    }
    return QStringLiteral("none");
}

reducer::PlayConfirmKind parseConfirmToken(const QString& token) {
    if (token == QLatin1String("closeApp")) { return reducer::PlayConfirmKind::CloseApp; }
    if (token == QLatin1String("forceClose")) { return reducer::PlayConfirmKind::ForceClose; }
    return reducer::PlayConfirmKind::None;
}

QString controlTokenString(reducer::OverlayControlToken token) {
    switch (token) {
    case reducer::OverlayControlToken::VideoBtn:
        return QStringLiteral("videoBtn");
    case reducer::OverlayControlToken::SoundBtn:
        return QStringLiteral("soundBtn");
    case reducer::OverlayControlToken::RosterBtn:
        return QStringLiteral("rosterBtn");
    case reducer::OverlayControlToken::KeyboardBtn:
        return QStringLiteral("keyboardBtn");
    case reducer::OverlayControlToken::DestinationBtn:
        return QStringLiteral("destinationBtn");
    case reducer::OverlayControlToken::CloseAppBtn:
        return QStringLiteral("closeAppBtn");
    case reducer::OverlayControlToken::LeaveBtn:
        return QStringLiteral("leaveBtn");
    case reducer::OverlayControlToken::None:
        break;
    }
    return {};
}

reducer::OverlayControlToken parseControlToken(const QString& token) {
    if (token == QLatin1String("videoBtn")) { return reducer::OverlayControlToken::VideoBtn; }
    if (token == QLatin1String("soundBtn")) { return reducer::OverlayControlToken::SoundBtn; }
    if (token == QLatin1String("rosterBtn")) { return reducer::OverlayControlToken::RosterBtn; }
    if (token == QLatin1String("keyboardBtn")) { return reducer::OverlayControlToken::KeyboardBtn; }
    if (token == QLatin1String("destinationBtn")) {
        return reducer::OverlayControlToken::DestinationBtn;
    }
    if (token == QLatin1String("closeAppBtn")) { return reducer::OverlayControlToken::CloseAppBtn; }
    if (token == QLatin1String("leaveBtn")) { return reducer::OverlayControlToken::LeaveBtn; }
    return reducer::OverlayControlToken::None;
}

reducer::PlayBackSource parseBackSource(const QString& source) {
    if (source == QLatin1String("gamepadB")) { return reducer::PlayBackSource::GamepadB; }
    if (source == QLatin1String("mouseBack")) { return reducer::PlayBackSource::MouseBack; }
    if (source == QLatin1String("scrimClick")) { return reducer::PlayBackSource::ScrimClick; }
    if (source == QLatin1String("drawerDone")) { return reducer::PlayBackSource::DrawerDone; }
    return reducer::PlayBackSource::Escape;
}

QString backEffectToken(reducer::PlayBackEffect eff) {
    switch (eff) {
    case reducer::PlayBackEffect::PoppedToOverlay:
        return QStringLiteral("poppedToOverlay");
    case reducer::PlayBackEffect::PoppedToVideo:
        return QStringLiteral("poppedToVideo");
    case reducer::PlayBackEffect::ExitFullScreen:
        return QStringLiteral("exitFullScreen");
    case reducer::PlayBackEffect::SummonOverlay:
        return QStringLiteral("summonOverlay");
    case reducer::PlayBackEffect::NoOp:
        break;
    }
    return QStringLiteral("noOp");
}

QString statusToneString(dish::screen::PlayStatusTone tone) {
    switch (tone) {
    case dish::screen::PlayStatusTone::Success:
        return QStringLiteral("success");
    case dish::screen::PlayStatusTone::Primary:
        return QStringLiteral("primary");
    case dish::screen::PlayStatusTone::OnSurface:
        return QStringLiteral("onSurface");
    case dish::screen::PlayStatusTone::Warning:
        return QStringLiteral("warning");
    case dish::screen::PlayStatusTone::Error:
        return QStringLiteral("error");
    case dish::screen::PlayStatusTone::Muted:
        return QStringLiteral("muted");
    }
    return QStringLiteral("muted");
}

QString pillSoundActionString(dish::screen::PlayPillSoundAction a) {
    switch (a) {
    case dish::screen::PlayPillSoundAction::Mute:
        return QStringLiteral("mute");
    case dish::screen::PlayPillSoundAction::Unmute:
        return QStringLiteral("unmute");
    case dish::screen::PlayPillSoundAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case dish::screen::PlayPillSoundAction::SoundHere:
        return QStringLiteral("soundHere");
    case dish::screen::PlayPillSoundAction::SoundNotSupported:
        return QStringLiteral("soundNotSupported");
    case dish::screen::PlayPillSoundAction::None:
        break;
    }
    return QStringLiteral("none");
}

QString pipelineDisplayToken(dish::screen::PipelineDisplayKind k) {
    switch (k) {
    case dish::screen::PipelineDisplayKind::VirtualDisplay:
        return QStringLiteral("virtualDisplay");
    case dish::screen::PipelineDisplayKind::PhysicalMonitor:
        return QStringLiteral("physicalMonitor");
    case dish::screen::PipelineDisplayKind::Unknown:
        break;
    }
    return {};
}

QString pipelineDynamicRangeToken(dish::screen::PipelineDynamicRange r) {
    switch (r) {
    case dish::screen::PipelineDynamicRange::Hdr10:
        return QStringLiteral("hdr10");
    case dish::screen::PipelineDynamicRange::Sdr:
        return QStringLiteral("sdr");
    case dish::screen::PipelineDynamicRange::Unknown:
        break;
    }
    return {};
}

QString pipelineSoundToken(dish::screen::PipelineSoundKind k) {
    switch (k) {
    case dish::screen::PipelineSoundKind::VirtualSound:
        return QStringLiteral("virtualSound");
    case dish::screen::PipelineSoundKind::SharedSpeakers:
        return QStringLiteral("sharedSpeakers");
    case dish::screen::PipelineSoundKind::Unknown:
        break;
    }
    return {};
}

QString appKindGlyph(const QString& kind, const QString& id) {
    if (kind == QLatin1String("desktop") || id == QLatin1String("desktop")) {
        return QStringLiteral("app-desktop");
    }
    if (kind == QLatin1String("steam") || id.startsWith(QLatin1String("steam"))) {
        return QStringLiteral("app-steam");
    }
    if (kind == QLatin1String("library") || kind == QLatin1String("playnite")) {
        return QStringLiteral("app-library");
    }
    return QStringLiteral("app");
}

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

QString localizedAppName(const models::ScreenAppDto& app) {
    if (isDesktopAppDto(app)) { return PlayUiController::tr("Desktop"); }
    return !app.name.isEmpty() ? app.name : app.id;
}

QString localizedLibraryItemName(const composer::LibraryAppItem& item) {
    if (item.isDesktop) { return PlayUiController::tr("Desktop"); }
    return !item.name.isEmpty() ? item.name : item.appId;
}

QString channelLayoutLabel(int ch) {
    if (ch >= 8) { return QStringLiteral("7.1"); }
    if (ch >= 6) { return QStringLiteral("5.1"); }
    return QStringLiteral("2.0");
}

QString moonlightVendorDisplayLabel(const QString& vendor) {
    if (vendor == QLatin1String("apollo")) { return QStringLiteral("Apollo"); }
    if (vendor == QLatin1String("vibepollo")) { return QStringLiteral("Vibepollo"); }
    if (vendor == QLatin1String("sunshine")) { return QStringLiteral("Sunshine"); }
    if (vendor == QLatin1String("wolf")) { return QStringLiteral("Wolf"); }
    if (vendor == QLatin1String("punktfunk")) { return QStringLiteral("Punktfunk"); }
    return PlayUiController::tr("Moonlight host");
}

QString localizeReconfigureNotice(composer::ReconfigureNoticeKind kind) {
    switch (kind) {
    case composer::ReconfigureNoticeKind::AppliesOnNextLaunch:
        return PlayUiController::tr("Applies on next launch.");
    case composer::ReconfigureNoticeKind::RestartStreamToApply:
        return PlayUiController::tr("Restart stream to apply.");
    case composer::ReconfigureNoticeKind::None:
        break;
    }
    return {};
}

} // namespace

PlayUiController::PlayUiController(composer::MultiStreamController* controller,
                                   source::DishNotifications* notifications, QObject* parent)
    : QObject(parent), controller_(controller), notifications_(notifications) {
    if (controller_ == nullptr) { return; }
    QObject::connect(controller_, &composer::MultiStreamController::bindingsMade, this,
                     &PlayUiController::onBindingsMade);
    QObject::connect(controller_, &composer::MultiStreamController::soundEndedNotice, this,
                     &PlayUiController::onSoundEndedNotice);
    QObject::connect(controller_, &composer::MultiStreamController::castTargetUnavailable, this,
                     &PlayUiController::onCastTargetUnavailable);
    QObject::connect(controller_, &composer::MultiStreamController::multiStreamErrorOccurred, this,
                     &PlayUiController::onMultiStreamError);
    QObject::connect(controller_, &composer::MultiStreamController::hostSleepCompleted, this,
                     &PlayUiController::onHostSleepCompleted);
    QObject::connect(controller_, &composer::MultiStreamController::adminStoppedStream, this,
                     &PlayUiController::onAdminStoppedStream);
    QObject::connect(controller_, &composer::MultiStreamController::stateChanged, this, [this] {
        if (controller_ != nullptr && !controller_->playSurfaceOpen() &&
            overlayStack_.isChromeInteractive()) {
            dismissAll(/*focusVideo=*/false);
        }
    });
}

QString PlayUiController::activeSubDrawer() const {
    return subDrawerToken(overlayStack_.activeSubDrawer());
}

QString PlayUiController::activeConfirm() const {
    return confirmToken(overlayStack_.activeConfirm());
}

QString PlayUiController::pendingOverlayFocus() const {
    return controlTokenString(overlayStack_.pendingOverlayFocus);
}

void PlayUiController::applyOverlayState(const reducer::PlayOverlayStackState& next) {
    const bool focusVideo = next.focusRootVideo;
    reducer::PlayOverlayStackState stored = next;
    stored.focusRootVideo = false;
    if (stored != overlayStack_) {
        overlayStack_ = stored;
        Q_EMIT overlayStackChanged();
    }
    if (focusVideo) { Q_EMIT focusRootVideoRequested(); }
}

void PlayUiController::summonOverlay(const QString& focusControl) {
    applyOverlayState(reducer::summonPlayOverlay(overlayStack_, parseControlToken(focusControl)));
}

void PlayUiController::openSubDrawer(const QString& drawer, const QString& openerControl) {
    applyOverlayState(reducer::openPlaySubDrawer(overlayStack_, parseSubDrawerToken(drawer),
                                                 parseControlToken(openerControl)));
}

void PlayUiController::openConfirm(const QString& confirm, const QString& openerControl) {
    applyOverlayState(reducer::openPlayConfirm(overlayStack_, parseConfirmToken(confirm),
                                               parseControlToken(openerControl)));
}

void PlayUiController::setSpecialKeysMenuOpen(bool open) {
    if (open) {
        applyOverlayState(reducer::openPlaySubMenu(overlayStack_));
        return;
    }
    if (overlayStack_.specialKeysMenuOpen()) {
        const auto step =
            reducer::handlePlayBack(overlayStack_, reducer::PlayBackSource::DrawerDone, false);
        applyOverlayState(step.next);
    }
}

void PlayUiController::toggleChromeChord() {
    applyOverlayState(reducer::togglePlayChromeChord(overlayStack_));
}

QString PlayUiController::handleBack(const QString& source, bool isFullScreen) {
    const auto step = reducer::handlePlayBack(overlayStack_, parseBackSource(source), isFullScreen);
    applyOverlayState(step.next);
    return backEffectToken(step.effect);
}

QString PlayUiController::handlePictureClick(bool pointerLocked) {
    const auto step = reducer::handlePlayPictureClick(overlayStack_, pointerLocked);
    applyOverlayState(step.next);
    return backEffectToken(step.effect);
}

void PlayUiController::dismissAll(bool focusVideo) {
    applyOverlayState(reducer::resetPlayOverlayStack(focusVideo));
}

QString PlayUiController::consumePendingOverlayFocus() {
    const QString tok = controlTokenString(overlayStack_.pendingOverlayFocus);
    if (overlayStack_.pendingOverlayFocus != reducer::OverlayControlToken::None) {
        overlayStack_.pendingOverlayFocus = reducer::OverlayControlToken::None;
        Q_EMIT overlayStackChanged();
    }
    return tok;
}

QString PlayUiController::ctaToken(reducer::StreamCtaKind kind) {
    switch (kind) {
    case reducer::StreamCtaKind::Play:
        return QStringLiteral("play");
    case reducer::StreamCtaKind::JoinStream:
        return QStringLiteral("joinStream");
    case reducer::StreamCtaKind::StartNewScreen:
        return QStringLiteral("startNewScreen");
    case reducer::StreamCtaKind::ReturnToStream:
        return QStringLiteral("returnToStream");
    case reducer::StreamCtaKind::LeaveStream:
        return QStringLiteral("leaveStream");
    case reducer::StreamCtaKind::OpenRemote:
        return QStringLiteral("openRemote");
    case reducer::StreamCtaKind::PullHere:
        return QStringLiteral("pullHere");
    case reducer::StreamCtaKind::StopCasting:
        return QStringLiteral("stopCasting");
    case reducer::StreamCtaKind::None:
        break;
    }
    return QStringLiteral("none");
}

QString PlayUiController::formatStatusText(const dish::screen::PlayStatus& status) {
    switch (status.kind) {
    case dish::screen::PlayStatusKind::StoppedResponding:
        return tr("Stopped responding");
    case dish::screen::PlayStatusKind::NotConnected:
        return tr("Not connected");
    case dish::screen::PlayStatusKind::Connecting:
        return tr("Connecting…");
    case dish::screen::PlayStatusKind::PcBusy:
        return tr("PC is busy");
    case dish::screen::PlayStatusKind::PcConnectionLost:
    case dish::screen::PlayStatusKind::StreamConnectionLost:
        return tr("Connection lost");
    case dish::screen::PlayStatusKind::Offline:
        return tr("Offline");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return tr("Needs pairing");
    case dish::screen::PlayStatusKind::IdentityChanged:
        return tr("Security identity changed");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::UpdateDish:
        return tr("Update needed");
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return tr("Needs Satellite %1 or later").arg(proto::kProtocolVersionScreen);
    case dish::screen::PlayStatusKind::ScreenOffOnPc:
        return tr("Screen off on the PC");
    case dish::screen::PlayStatusKind::ScreenNotSupported:
        return tr("Screen not supported");
    case dish::screen::PlayStatusKind::ScreenNotAvailable:
        return tr("Screen not available");
    case dish::screen::PlayStatusKind::Starting:
        return tr("Starting…");
    case dish::screen::PlayStatusKind::ShowingHere:
        return tr("Showing here");
    case dish::screen::PlayStatusKind::OnCastTv:
        return tr("On %1").arg(QString::fromStdString(status.castName));
    case dish::screen::PlayStatusKind::OnAnotherDevice:
        return tr("On another device");
    case dish::screen::PlayStatusKind::CouldNotStart:
        return tr("Couldn’t start");
    case dish::screen::PlayStatusKind::CouldNotShow:
        return tr("Couldn’t show the screen");
    case dish::screen::PlayStatusKind::Stopped:
        return tr("Stopped");
    case dish::screen::PlayStatusKind::AdminStopped:
        return tr("Stopped on PC");
    case dish::screen::PlayStatusKind::AppClosed:
        return tr("App closed");
    case dish::screen::PlayStatusKind::Ready:
        return tr("Ready");
    }
    return tr("Ready");
}

QString PlayUiController::formatFixLabel(dish::screen::PlayStatusKind kind, bool& tonal) {
    tonal = false;
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
        return tr("Try again");
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return tr("Reconnect now");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return tr("Pair again");
    case dish::screen::PlayStatusKind::IdentityChanged:
        tonal = true;
        return tr("Pair again");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return tr("How to update");
    case dish::screen::PlayStatusKind::UpdateDish:
        return tr("Update Dish");
    default:
        return {};
    }
}

QString PlayUiController::formatFixAction(dish::screen::PlayStatusKind kind) {
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return QStringLiteral("reconnect");
    case dish::screen::PlayStatusKind::NeedsPairing:
    case dish::screen::PlayStatusKind::IdentityChanged:
        return QStringLiteral("pair");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return QStringLiteral("updateSatellite");
    case dish::screen::PlayStatusKind::UpdateDish:
        return QStringLiteral("updateDish");
    default:
        return {};
    }
}

void PlayUiController::onBindingsMade(const QString&, const QString& pcName,
                                      const std::vector<composer::BoundPadRecord>& boundPads) {
    if (notifications_ == nullptr || boundPads.empty()) { return; }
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
    notifications_->postActionable(std::move(n), [this, ids = std::move(ids)] {
        if (controller_ != nullptr) { controller_->unbindPads(ids); }
    });
}

void PlayUiController::onSoundEndedNotice(dish::screen::SoundEndNotice notice) {
    if (notifications_ == nullptr || notice == dish::screen::SoundEndNotice::None) { return; }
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
    notifications_->post(std::move(n));
}

void PlayUiController::onCastTargetUnavailable(const QString& targetName) {
    if (notifications_ == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.castUnavailable");
    n.severity = models::DishNotification::Severity::Warn;
    n.message = !targetName.isEmpty() ? tr("%1 is no longer available.").arg(targetName)
                                      : tr("That TV is no longer available.");
    notifications_->post(std::move(n));
}

void PlayUiController::onMultiStreamError(const QString&, reducer::MultiStreamErrorKind kind,
                                          const QString&, const QString& installedVersion,
                                          const QString& bundledVersion) {
    if (notifications_ == nullptr) { return; }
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
    notifications_->post(std::move(n));
}

void PlayUiController::onHostSleepCompleted(const QString&, composer::HostSleepOutcome outcome) {
    if (notifications_ == nullptr) { return; }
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
    notifications_->post(std::move(n));
}

void PlayUiController::onAdminStoppedStream(const QString&, const QString& pcName) {
    if (notifications_ == nullptr) { return; }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.adminStopped");
    n.severity = models::DishNotification::Severity::Warn;
    n.message = !pcName.isEmpty() ? tr("Stopped on %1.").arg(pcName) : tr("Stopped on PC.");
    notifications_->post(std::move(n));
}

QString PlayUiController::playSurfaceTitle() const {
    if (controller_ == nullptr) { return {}; }
    const auto v = controller_->activePlayView();
    if (!v.open) { return {}; }
    if (v.reconnecting) { return v.pcName; }
    const QString appLabel = v.appIsDesktop ? tr("Desktop") : v.appName;
    return !appLabel.isEmpty() ? QStringLiteral("%1 · %2").arg(appLabel, v.pcName) : v.pcName;
}

QString PlayUiController::playSurfaceStatus() const {
    if (controller_ == nullptr) { return {}; }
    const auto v = controller_->activePlayView();
    if (!v.open) { return {}; }
    dish::screen::PlayPillInputs in;
    in.appStarting = v.appStarting;
    in.hasFirstFrame = v.hasFirstFrame;
    in.viewerStalled = v.viewerStalled;
    in.cannotCapture = v.cannotCapture;
    in.closingApp = v.closingApp;
    in.stillRunningTransient = v.stillRunningTransient;
    in.soundFailedTransient = v.soundFailedTransient;
    in.soundOffTransient = v.soundOffTransient;
    switch (dish::screen::playPillStatusFor(in)) {
    case dish::screen::PlayPillStatus::Starting:
        return tr("Starting…");
    case dish::screen::PlayPillStatus::StoppedResponding:
        return tr("Stopped responding");
    case dish::screen::PlayPillStatus::ScreenNotAvailable:
        return tr("Screen not available");
    case dish::screen::PlayPillStatus::Closing:
        return tr("Closing…");
    case dish::screen::PlayPillStatus::StillRunning:
        return !v.stillRunningAppName.isEmpty()
                   ? tr("%1 is still running.").arg(v.stillRunningAppName)
                   : tr("Still running");
    case dish::screen::PlayPillStatus::CouldNotPlaySound:
        return tr("Couldn’t play the sound");
    case dish::screen::PlayPillStatus::SoundOff:
        return tr("Sound off");
    case dish::screen::PlayPillStatus::Idle:
        return {};
    }
    return {};
}

QString PlayUiController::playSurfaceStats() const {
    if (controller_ == nullptr || !controller_->playSurfaceOpen()) { return {}; }
    const source::screen::PictureStats s = controller_->frameExchange()->stats();
    if (s.width == 0U || s.height == 0U) { return {}; }
    const int roundedFps = static_cast<int>((s.fps10x + 5U) / 10U);
    std::uint32_t delayMs = s.delayMs;
    if (const auto* act = controller_->media().activeStream();
        act != nullptr && act->counters != nullptr) {
        const std::uint64_t latUs = act->counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            delayMs = static_cast<std::uint32_t>((latUs + 500ULL) / 1'000ULL);
        }
    }
    return tr("%1 × %2 · %3 fps · %4 ms").arg(s.width).arg(s.height).arg(roundedFps).arg(delayMs);
}

QString PlayUiController::resolvedAutoDisplaySummary() const {
    const auto probe = controller_ != nullptr ? controller_->settings().currentDisplayProbe()
                                              : dish::screen::DisplayProbeSnapshot{};
    return tr("Auto (%1)")
        .arg(QString::fromStdString(dish::screen::formatDisplayProbeSummary(probe)));
}

QVariantMap PlayUiController::playTelemetryState() const {
    QVariantMap out;
    if (controller_ == nullptr) { return out; }
    const auto v = controller_->activePlayView();
    if (!v.open) { return out; }

    const dish::screen::TelemetryHudLines lines =
        dish::screen::formatTelemetryHud(v.telemetryInput);
    const QString l1 = QString::fromStdString(lines.resolutionFps);
    const QString l2 = QString::fromStdString(lines.codecStrategy);
    const QString l3 = QString::fromStdString(lines.latency);
    const QString l4 = QString::fromStdString(lines.bitrateLossAudio);
    out.insert(QStringLiteral("line1"), l1);
    out.insert(QStringLiteral("line2"), l2);
    out.insert(QStringLiteral("line3"), l3);
    out.insert(QStringLiteral("line4"), l4);
    out.insert(QStringLiteral("telemetryLine1"), l1);
    out.insert(QStringLiteral("telemetryLine2"), l2);
    out.insert(QStringLiteral("telemetryLine3"), l3);
    out.insert(QStringLiteral("telemetryLine4"), l4);
    out.insert(QStringLiteral("hdrActive"), v.hdrActive);
    out.insert(QStringLiteral("soundPlaying"), v.soundPlaying);
    out.insert(QStringLiteral("soundBackend"), v.soundBackend);
    out.insert(QStringLiteral("soundChannels"), v.soundChannels);
    out.insert(QStringLiteral("soundCapturedChannels"), v.soundCapturedChannels);
    out.insert(QStringLiteral("soundBitrateKbps"), v.soundBitrateKbps);
    out.insert(QStringLiteral("soundStrategyActive"), v.soundStrategyActive);
    out.insert(QStringLiteral("soundOutputName"), v.soundOutputName);
    out.insert(QStringLiteral("soundWaitingFrames"), v.soundWaitingFrames);
    out.insert(QStringLiteral("soundWantedFrames"), v.soundWantedFrames);
    out.insert(QStringLiteral("soundUnderruns"), v.soundUnderruns);

    const QString chLbl = channelLayoutLabel(v.soundChannels > 0 ? v.soundChannels : 2);
    const QString chain = !v.soundOutputName.isEmpty()
                              ? QStringLiteral("%1 · %2 kbps · %3")
                                    .arg(chLbl)
                                    .arg(v.soundBitrateKbps)
                                    .arg(v.soundOutputName)
                              : QStringLiteral("%1 · %2 kbps").arg(chLbl).arg(v.soundBitrateKbps);
    out.insert(QStringLiteral("audioChain"), chain);
    return out;
}

QVariantMap PlayUiController::playWindowState() const {
    QVariantMap out;
    if (controller_ == nullptr) {
        out.insert(QStringLiteral("open"), false);
        return out;
    }
    const auto v = controller_->activePlayView();
    out.insert(QStringLiteral("open"), v.open);
    if (!v.open) { return out; }

    const QString appLabel = v.appIsDesktop ? tr("Desktop") : v.appName;
    const QString title =
        !appLabel.isEmpty() ? QStringLiteral("%1 · %2").arg(appLabel, v.pcName) : v.pcName;
    const QVariantMap hud = playTelemetryState();

    out.insert(QStringLiteral("pcId"), v.connectionId);
    out.insert(QStringLiteral("pcLabel"), v.pcName);
    out.insert(QStringLiteral("appId"), v.appId);
    out.insert(QStringLiteral("appKind"), v.appKind);
    out.insert(QStringLiteral("appName"), appLabel);
    out.insert(QStringLiteral("title"), title);
    out.insert(QStringLiteral("reconnecting"), v.reconnecting);
    out.insert(QStringLiteral("isMoonlight"), v.isMoonlight);
    out.insert(QStringLiteral("inputMode"), v.inputMode);
    out.insert(QStringLiteral("hasFirstFrame"), v.hasFirstFrame);
    out.insert(QStringLiteral("appStarting"), v.appStarting);
    out.insert(QStringLiteral("viewerStalled"), v.viewerStalled);
    out.insert(QStringLiteral("cannotCapture"), v.cannotCapture);
    out.insert(QStringLiteral("closingApp"), v.closingApp);
    out.insert(QStringLiteral("appStillRunning"), v.appStillRunning);
    out.insert(QStringLiteral("stillRunningAppId"), v.stillRunningAppId);
    out.insert(QStringLiteral("stillRunningAppName"), v.stillRunningAppName);
    out.insert(QStringLiteral("stillRunningTransient"), v.stillRunningTransient);
    out.insert(QStringLiteral("soundFailedTransient"), v.soundFailedTransient);
    out.insert(QStringLiteral("soundOffTransient"), v.soundOffTransient);

    const bool soundElsewhere =
        v.pillSoundAction == dish::screen::PlayPillSoundAction::SoundWithScreen ||
        v.pillSoundAction == dish::screen::PlayPillSoundAction::SoundHere;
    out.insert(QStringLiteral("mutedLocally"), v.mutedLocally);
    out.insert(QStringLiteral("userLocalSoundMuted"), v.userLocalSoundMuted);
    out.insert(QStringLiteral("soundMuted"), v.mutedLocally);
    out.insert(QStringLiteral("soundElsewhere"), soundElsewhere);
    out.insert(QStringLiteral("hostSoundSupported"), v.hostSoundSupported);
    out.insert(QStringLiteral("audioReceiving"), v.audioReceiving);
    out.insert(QStringLiteral("soundPlaying"), v.soundPlaying);
    out.insert(QStringLiteral("soundBackend"), v.soundBackend);
    out.insert(QStringLiteral("soundChannels"), v.soundChannels);
    out.insert(QStringLiteral("soundCapturedChannels"), v.soundCapturedChannels);
    out.insert(QStringLiteral("soundBitrateKbps"), v.soundBitrateKbps);
    out.insert(QStringLiteral("soundStrategyActive"), v.soundStrategyActive);
    out.insert(QStringLiteral("soundStrategyLockedByHost"), v.soundStrategyLockedByHost);
    out.insert(QStringLiteral("soundRecovering"), v.soundRecovering);
    out.insert(QStringLiteral("hostSoundPeriodMs"), v.hostSoundPeriodMs);
    out.insert(QStringLiteral("soundOutputName"), v.soundOutputName);
    out.insert(QStringLiteral("soundMaxChannels"), v.soundMaxChannels);
    out.insert(QStringLiteral("soundWaitingFrames"), v.soundWaitingFrames);
    out.insert(QStringLiteral("soundWantedFrames"), v.soundWantedFrames);
    out.insert(QStringLiteral("soundUnderruns"), v.soundUnderruns);
    out.insert(QStringLiteral("audioPlace"), v.audioPlace);
    out.insert(QStringLiteral("audioCastName"), v.audioCastName);
    out.insert(QStringLiteral("audioRoute"), v.audioRoute);
    // D-110: Audio stream drawer opens on BOTH Satellite AND Moonlight!
    out.insert(QStringLiteral("soundAction"),
               v.reconnecting ? QStringLiteral("none") : QStringLiteral("audioStream"));
    out.insert(QStringLiteral("pillSoundAction"), pillSoundActionString(v.pillSoundAction));

    out.insert(QStringLiteral("pictureFigures"), playSurfaceStats());
    out.insert(QStringLiteral("codec"), v.codec);
    out.insert(QStringLiteral("captureStrategy"), v.captureStrategy);
    out.insert(QStringLiteral("hdrActive"), v.hdrActive);
    out.insert(QStringLiteral("hdrMaxLuminanceNits"), v.hdrMaxLuminanceNits);
    out.insert(QStringLiteral("hdrMinLuminanceTenThousandths"), v.hdrMinLuminanceTenThousandths);
    out.insert(QStringLiteral("hdrMaxCll"), v.hdrMaxCll);
    out.insert(QStringLiteral("hdrMaxFall"), v.hdrMaxFall);
    out.insert(QStringLiteral("cursorSeparate"), v.cursorSeparate);
    out.insert(QStringLiteral("supportsMultiStream"), v.supportsMultiStream);
    out.insert(QStringLiteral("activeMultiStreamId"), v.activeMultiStreamId);
    out.insert(QStringLiteral("viewerCount"), v.viewerCount);
    out.insert(QStringLiteral("isAdmin"), v.isAdmin);
    out.insert(QStringLiteral("panicMuteGuests"), v.panicMuteGuests);
    out.insert(QStringLiteral("showCloseApp"),
               !v.reconnecting && (v.isMoonlight || (!v.appId.isEmpty() && !v.appIsDesktop)));
    out.insert(QStringLiteral("reconfigureStatus"), v.reconfigureStatus);
    out.insert(QStringLiteral("reconfigureNotice"),
               localizeReconfigureNotice(v.reconfigureNoticeKind));
    out.insert(QStringLiteral("diagnosticKind"), v.diagnosticKind);
    out.insert(QStringLiteral("diagnosticToken"), v.diagnosticKind);
    out.insert(QStringLiteral("switchApps"),
               !v.reconnecting ? allAppsFor(v.connectionId) : QVariantList{});
    out.insert(QStringLiteral("telemetryLine1"), hud.value(QStringLiteral("telemetryLine1")));
    out.insert(QStringLiteral("telemetryLine2"), hud.value(QStringLiteral("telemetryLine2")));
    out.insert(QStringLiteral("telemetryLine3"), hud.value(QStringLiteral("telemetryLine3")));
    out.insert(QStringLiteral("telemetryLine4"), hud.value(QStringLiteral("telemetryLine4")));
    return out;
}

QVariantList PlayUiController::allAppsFor(const QString& connectionId) const {
    QVariantList out;
    if (controller_ == nullptr || connectionId.isEmpty()) { return out; }
    const auto items = controller_->sortedAppsFor(connectionId);
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        const QString locName = localizedLibraryItemName(item);
        QVariantMap row;
        row.insert(QStringLiteral("appId"), item.appId);
        row.insert(QStringLiteral("name"), locName);
        row.insert(QStringLiteral("sortTitle"),
                   item.sortTitle.isEmpty() ? locName : item.sortTitle);
        row.insert(QStringLiteral("kind"), item.kind);
        row.insert(QStringLiteral("category"), item.category);
        row.insert(QStringLiteral("source"), item.source);
        row.insert(QStringLiteral("glyph"), appKindGlyph(item.kind, item.appId));
        row.insert(QStringLiteral("installed"), item.installed);
        row.insert(QStringLiteral("running"), item.running);
        row.insert(QStringLiteral("closing"), item.closing);
        row.insert(QStringLiteral("stillRunning"), item.stillRunning);
        row.insert(QStringLiteral("closable"), item.closable);
        row.insert(QStringLiteral("lastPlayed"), static_cast<qint64>(item.lastPlayed));
        row.insert(QStringLiteral("playtimeMinutes"), item.playtimeMinutes);
        row.insert(QStringLiteral("sizeOnDiskBytes"), static_cast<quint64>(item.sizeOnDiskBytes));
        row.insert(QStringLiteral("releaseYear"), item.releaseYear);
        row.insert(QStringLiteral("genres"), item.genres);
        row.insert(QStringLiteral("favorite"), item.favorite);
        row.insert(QStringLiteral("hidden"), item.hidden);
        row.insert(QStringLiteral("hdrSupported"), item.hdrSupported);
        row.insert(QStringLiteral("hasCustomSettings"), item.hasCustomSettings);
        row.insert(QStringLiteral("monogram"), item.monogram);
        row.insert(QStringLiteral("fallbackPaletteIdx"), item.fallbackPaletteIdx);
        row.insert(QStringLiteral("hasArt"), item.hasArt);
        row.insert(QStringLiteral("artAvailable"), item.artAvailable);
        row.insert(QStringLiteral("artAspect"), item.artAspect);
        row.insert(QStringLiteral("artUrl"), item.artUrl);
        row.insert(QStringLiteral("hasHeroArt"), item.hasHeroArt);
        row.insert(QStringLiteral("heroArtAvailable"), item.heroArtAvailable);
        row.insert(QStringLiteral("heroArtUrl"), item.heroArtUrl);
        row.insert(QStringLiteral("hasLogoArt"), item.hasLogoArt);
        row.insert(QStringLiteral("logoArtAvailable"), item.logoArtAvailable);
        row.insert(QStringLiteral("logoArtUrl"), item.logoArtUrl);
        out.push_back(row);
    }
    return out;
}

QVariantMap PlayUiController::hostStreamCapabilitiesFor(const QString& connectionId) const {
    QVariantMap out;
    if (controller_ == nullptr) {
        out.insert(QStringLiteral("known"), false);
        out.insert(QStringLiteral("liveReconfigureSupported"), true);
        return out;
    }
    const auto caps = controller_->settings().hostStreamCapabilitiesFor(connectionId);
    out.insert(QStringLiteral("known"), caps.known);
    out.insert(QStringLiteral("liveReconfigureSupported"), caps.liveReconfigureSupported);
    if (!caps.known) { return out; }
    out.insert(QStringLiteral("codecs"), caps.codecs);
    out.insert(QStringLiteral("chroma444"), caps.chroma444);
    out.insert(QStringLiteral("pyrowave"), caps.pyrowave);
    out.insert(QStringLiteral("hdr10Supported"), caps.hdr10Supported);
    out.insert(QStringLiteral("virtualDisplayMaxWidth"), caps.virtualDisplayMaxWidth);
    out.insert(QStringLiteral("virtualDisplayMaxHeight"), caps.virtualDisplayMaxHeight);
    out.insert(QStringLiteral("virtualDisplayMaxRefreshHz"), caps.virtualDisplayMaxRefreshHz);
    out.insert(QStringLiteral("physicalMaxRefreshHz"), caps.physicalMaxRefreshHz);
    out.insert(QStringLiteral("maxEncoderWidth"), caps.maxEncoderWidth);
    out.insert(QStringLiteral("maxEncoderHeight"), caps.maxEncoderHeight);
    out.insert(QStringLiteral("pacingModes"), caps.pacingModes);
    return out;
}

QVariantList PlayUiController::activeCastSessions() const {
    QVariantList out;
    if (controller_ == nullptr) { return out; }
    for (const auto& pc : controller_->knownPcViews()) {
        if (pc.isMoonlight || !pc.hasScreenState ||
            pc.lastState.video.on != QLatin1String("cast")) {
            continue;
        }
        QVariantMap row;
        row.insert(QStringLiteral("connectionId"), pc.connectionId);
        row.insert(QStringLiteral("pcName"), pc.name);
        row.insert(QStringLiteral("tvName"), pc.lastState.video.name);
        row.insert(QStringLiteral("targetId"), pc.lastState.video.target);
        row.insert(QStringLiteral("sentBySelf"),
                   pc.lastState.video.sentBy == QLatin1String("self"));
        QString appName;
        if (pc.lastState.app.has_value()) {
            const QString aid = pc.lastState.app->id;
            for (const auto& a : pc.lastState.apps) {
                if (a.id == aid) {
                    appName = localizedAppName(a);
                    break;
                }
            }
            if (appName.isEmpty() && aid == QLatin1String("desktop")) { appName = tr("Desktop"); }
        }
        row.insert(QStringLiteral("appName"), appName);
        row.insert(QStringLiteral("overlayMode"), pc.castOverlayMode);
        row.insert(QStringLiteral("soundHereOn"),
                   pc.snapshot.audioRoute == dish::screen::AudioRoute::Device &&
                       dish::screen::effectiveAudioOn(pc.snapshot) == dish::screen::PlaceOn::Self);
        out.push_back(row);
    }
    return out;
}

namespace {

QVariantMap emptyMultiStreamStateMap(bool supported) {
    QVariantMap out;
    out.insert(QStringLiteral("supported"), supported);
    out.insert(QStringLiteral("streams"), QVariantList{});
    out.insert(QStringLiteral("sessions"), QVariantList{});
    out.insert(QStringLiteral("displays"), QVariantList{});
    out.insert(QStringLiteral("unusedPhysicalDisplays"), QVariantList{});
    out.insert(QStringLiteral("roster"), QVariantList{});
    out.insert(QStringLiteral("isAdmin"), false);
    out.insert(QStringLiteral("panicMuted"), false);
    out.insert(QStringLiteral("panicMutedGuests"), false);
    out.insert(QStringLiteral("panicMuteGuests"), false);
    out.insert(QStringLiteral("virtualDisplayAvailable"), false);
    out.insert(QStringLiteral("canJoinActiveStream"), false);
    out.insert(QStringLiteral("canStartSeparateScreen"), false);
    out.insert(QStringLiteral("canCreateVirtualDisplay"), false);
    out.insert(QStringLiteral("hasUnusedPhysicalDisplay"), false);
    out.insert(QStringLiteral("hasOtherViewer"), false);
    out.insert(QStringLiteral("activeStreamId"), QString());
    out.insert(QStringLiteral("activeDisplayId"), QString());
    out.insert(QStringLiteral("activeViewerCount"), 0);
    out.insert(QStringLiteral("separateScreenReason"), QString());
    out.insert(QStringLiteral("virtualDisplayUnavailableReason"), QString());
    out.insert(QStringLiteral("primaryCta"), QStringLiteral("play"));
    out.insert(QStringLiteral("secondaryCta"), QStringLiteral("none"));
    return out;
}

QString labelForMultiStreamDisplay(const composer::PcRecordView& pc, const QString& displayId,
                                   const QString& kind) {
    for (const auto& d : pc.displays) {
        if (d.id == displayId && !d.label.isEmpty()) { return d.label; }
    }
    return kind == QLatin1String("virtual") ? PlayUiController::tr("Virtual screen")
                                            : PlayUiController::tr("Primary screen");
}

QVariantList buildMultiStreamViewers(const models::MultiStreamInfoDto& st, bool isOwn) {
    QVariantList streamViewers;
    if (!st.viewers.isEmpty()) {
        for (const auto& v : st.viewers) {
            QVariantMap vm;
            vm.insert(QStringLiteral("deviceId"), v.deviceId);
            vm.insert(QStringLiteral("deviceName"), v.deviceName);
            vm.insert(QStringLiteral("role"), v.role);
            vm.insert(QStringLiteral("inputPolicy"), v.inputPolicy);
            vm.insert(QStringLiteral("isSelf"), v.isSelf);
            vm.insert(QStringLiteral("isOwner"), v.isOwner);
            vm.insert(QStringLiteral("streamId"), v.streamId.isEmpty() ? st.streamId : v.streamId);
            vm.insert(QStringLiteral("displayId"),
                      v.displayId.isEmpty() ? st.displayId : v.displayId);
            streamViewers.push_back(vm);
        }
        return streamViewers;
    }

    QVariantMap vm;
    vm.insert(QStringLiteral("deviceId"), st.ownerDeviceId);
    vm.insert(QStringLiteral("deviceName"), !st.ownerDeviceName.isEmpty()
                                                ? st.ownerDeviceName
                                                : (isOwn ? PlayUiController::tr("This device")
                                                         : PlayUiController::tr("Another device")));
    vm.insert(QStringLiteral("role"), st.ownerRole);
    vm.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
    vm.insert(QStringLiteral("isSelf"), isOwn);
    vm.insert(QStringLiteral("isOwner"), true);
    vm.insert(QStringLiteral("streamId"), st.streamId);
    vm.insert(QStringLiteral("displayId"), st.displayId);
    streamViewers.push_back(vm);
    return streamViewers;
}

QVariantList buildMultiStreamEntries(const composer::PcRecordView& pc, QString& ownPolicy) {
    QVariantList streamsList;
    for (const auto& st : pc.multiStreams) {
        const bool isOwn = st.isOwnStream || (!pc.activeMultiStreamId.isEmpty() &&
                                              st.streamId == pc.activeMultiStreamId);
        if (isOwn && !st.inputPolicy.isEmpty()) { ownPolicy = st.inputPolicy; }
        const QVariantList streamViewers = buildMultiStreamViewers(st, isOwn);

        QVariantMap m;
        m.insert(QStringLiteral("streamId"), st.streamId);
        m.insert(QStringLiteral("displayId"), st.displayId);
        m.insert(QStringLiteral("displayKind"), st.displayKind);
        m.insert(QStringLiteral("displayLabel"),
                 labelForMultiStreamDisplay(pc, st.displayId, st.displayKind));
        m.insert(QStringLiteral("appId"), st.appId);
        m.insert(QStringLiteral("appName"), st.appName);
        m.insert(QStringLiteral("ownerDeviceId"), st.ownerDeviceId);
        m.insert(QStringLiteral("ownerDeviceName"), st.ownerDeviceName);
        m.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
        m.insert(QStringLiteral("audioRoute"), st.audioRoute);
        m.insert(QStringLiteral("viewerCount"),
                 std::max(st.viewerCount, static_cast<int>(streamViewers.size())));
        m.insert(QStringLiteral("viewers"), streamViewers);
        m.insert(QStringLiteral("isOwnStream"), isOwn);
        m.insert(QStringLiteral("canJoin"), st.canJoin);
        m.insert(QStringLiteral("canTakeOver"), st.canTakeOver || pc.isAdmin);
        streamsList.push_back(m);
    }
    return streamsList;
}

QVariantList buildMultiStreamSessions(const composer::PcRecordView& pc) {
    QVariantList sessionsList;
    for (const auto& s : pc.sessions) {
        QVariantMap sm;
        sm.insert(QStringLiteral("displayId"), s.displayId);
        sm.insert(QStringLiteral("displayLabel"),
                  !s.displayLabel.isEmpty()
                      ? s.displayLabel
                      : labelForMultiStreamDisplay(pc, s.displayId, s.displayKind));
        sm.insert(QStringLiteral("displayKind"), s.displayKind);
        sm.insert(QStringLiteral("appId"), s.appId);
        sm.insert(QStringLiteral("appName"), s.appName);
        sm.insert(QStringLiteral("appState"), s.appState);
        sm.insert(QStringLiteral("viewerCount"), s.viewerCount);
        sm.insert(QStringLiteral("joinable"), s.joinable);
        sm.insert(QStringLiteral("isOwn"), s.isOwn);
        sm.insert(QStringLiteral("hasAudio"), s.hasAudio);
        sm.insert(QStringLiteral("includesCast"), s.includesCast);
        sm.insert(QStringLiteral("castTargetName"), s.castTargetName);
        sessionsList.push_back(sm);
    }
    return sessionsList;
}

QVariantList buildMultiStreamDisplays(const composer::PcRecordView& pc,
                                      QVariantList& unusedPhysicalOut) {
    QVariantList displaysList;
    for (const auto& d : pc.displays) {
        QVariantMap dm;
        dm.insert(QStringLiteral("id"), d.id);
        dm.insert(QStringLiteral("label"), d.label);
        dm.insert(QStringLiteral("kind"), d.kind);
        dm.insert(QStringLiteral("width"), d.width);
        dm.insert(QStringLiteral("height"), d.height);
        dm.insert(QStringLiteral("refreshHz"), d.refreshHz);
        dm.insert(QStringLiteral("hdr10"), d.hdr10);
        dm.insert(QStringLiteral("primary"), d.primary);
        dm.insert(QStringLiteral("attachCount"), d.attachCount);
        dm.insert(QStringLiteral("inUse"), d.inUse);
        displaysList.push_back(dm);
        if (d.kind == QLatin1String("physical") && d.attachCount == 0 && !d.inUse) {
            unusedPhysicalOut.push_back(dm);
        }
    }
    return displaysList;
}

QVariantList buildMultiStreamRoster(const composer::PcRecordView& pc, QString& ownPolicy) {
    QVariantList rosterList;
    for (const auto& r : pc.roster) {
        if (r.isSelf) { ownPolicy = r.inputPolicy; }
        QVariantMap rm;
        rm.insert(QStringLiteral("deviceId"), r.deviceId);
        rm.insert(QStringLiteral("deviceName"), r.deviceName);
        rm.insert(QStringLiteral("role"), r.role);
        rm.insert(QStringLiteral("inputPolicy"), r.inputPolicy);
        rm.insert(QStringLiteral("isSelf"), r.isSelf);
        rm.insert(QStringLiteral("isOwner"), r.isOwner);
        rm.insert(QStringLiteral("streamId"), r.streamId);
        rm.insert(QStringLiteral("displayId"), r.displayId);
        rm.insert(QStringLiteral("platform"), r.platform);
        rosterList.push_back(rm);
    }
    return rosterList;
}

QVariantMap buildVddMap(const composer::PcRecordView& pc) {
    QVariantMap vddMap;
    vddMap.insert(QStringLiteral("id"), pc.vdd.id);
    vddMap.insert(QStringLiteral("installed"), pc.vdd.installed);
    vddMap.insert(QStringLiteral("version"), pc.vdd.version);
    vddMap.insert(QStringLiteral("bundledVersion"), pc.vdd.bundledVersion);
    vddMap.insert(QStringLiteral("versionState"), pc.vdd.versionState);
    vddMap.insert(QStringLiteral("ready"), reducer::isVirtualDisplayDriverReady(pc.msState.vdd));
    vddMap.insert(QStringLiteral("maxDisplays"), pc.vdd.maxDisplays);
    return vddMap;
}

void populateMultiStreamFlags(QVariantMap& out, const composer::PcRecordView& pc,
                              const QString& activeDisplayId, bool hasUnusedPhysical,
                              const QString& ownPolicy) {
    out.insert(QStringLiteral("isAdmin"), pc.isAdmin);
    out.insert(QStringLiteral("panicMuted"), pc.panicMuteGuests);
    out.insert(QStringLiteral("panicMutedGuests"), pc.panicMuteGuests);
    out.insert(QStringLiteral("panicMuteGuests"), pc.panicMuteGuests);
    out.insert(QStringLiteral("virtualDisplayAvailable"), pc.canCreateVirtualDisplay);
    out.insert(QStringLiteral("canJoinActiveStream"),
               pc.canJoinActiveStream || pc.hasOtherViewer || !activeDisplayId.isEmpty());
    out.insert(QStringLiteral("canStartSeparateScreen"),
               reducer::canStartSeparateScreenFor(pc.msState));
    out.insert(QStringLiteral("canCreateVirtualDisplay"), pc.canCreateVirtualDisplay);
    out.insert(QStringLiteral("hasUnusedPhysicalDisplay"),
               pc.hasUnusedPhysicalDisplay || hasUnusedPhysical);
    out.insert(QStringLiteral("maxVirtualDisplays"), pc.maxVirtualDisplays);
    out.insert(QStringLiteral("activeVirtualDisplays"), pc.activeVirtualDisplays);
    out.insert(QStringLiteral("activeViewerCount"), pc.activeViewerCount);
    out.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);
    out.insert(QStringLiteral("activeStreamId"), pc.activeMultiStreamId);
    out.insert(QStringLiteral("activeDisplayId"), activeDisplayId);
    out.insert(QStringLiteral("separateScreenReason"), pc.separateScreenReason);
    out.insert(QStringLiteral("virtualDisplayUnavailableReason"),
               pc.virtualDisplayUnavailableReason);
    out.insert(QStringLiteral("ownInputPolicy"), ownPolicy);
}

} // namespace

QVariantMap PlayUiController::multiStreamStateFor(const QString& connectionId) const {
    const bool supported = controller_ != nullptr && controller_->supportsMultiStream(connectionId);
    const auto optPc = controller_ != nullptr ? controller_->pcViewFor(connectionId) : std::nullopt;
    if (!supported || !optPc.has_value()) { return emptyMultiStreamStateMap(supported); }
    const auto& pc = *optPc;

    QString ownPolicy = QStringLiteral("interactive");
    QVariantList unusedPhysicalList;
    const QVariantList streamsList = buildMultiStreamEntries(pc, ownPolicy);
    const QVariantList sessionsList = buildMultiStreamSessions(pc);
    const QVariantList displaysList = buildMultiStreamDisplays(pc, unusedPhysicalList);
    const QVariantList rosterList = buildMultiStreamRoster(pc, ownPolicy);
    const QString activeDisplayId =
        QString::fromStdString(reducer::findPrimaryActiveDisplayId(pc.msState));

    QVariantMap out;
    out.insert(QStringLiteral("supported"), supported);
    out.insert(QStringLiteral("streams"), streamsList);
    out.insert(QStringLiteral("sessions"), sessionsList);
    out.insert(QStringLiteral("displays"), displaysList);
    out.insert(QStringLiteral("unusedPhysicalDisplays"), unusedPhysicalList);
    out.insert(QStringLiteral("roster"), rosterList);
    out.insert(QStringLiteral("vdd"), buildVddMap(pc));
    populateMultiStreamFlags(out, pc, activeDisplayId, !unusedPhysicalList.isEmpty(), ownPolicy);
    out.insert(QStringLiteral("primaryCta"), ctaToken(pc.cta.primary));
    out.insert(QStringLiteral("secondaryCta"), ctaToken(pc.cta.secondary));
    return out;
}

QVariantList PlayUiController::playCards() const {
    QVariantList cards;
    if (controller_ == nullptr) { return cards; }
    const auto artCache = controller_->artCache();
    const bool satOpen = controller_->isSatellitePlayOpen();
    const bool mlOpen = controller_->isMoonlightPlayOpen();
    const QString openConn = controller_->playSurfaceConnectionId();
    const QString openApp = controller_->currentPlayAppId();

    for (const auto& pc : controller_->knownPcViews()) {
        if (pc.isMoonlight) {
            const auto items = controller_->sortedAppsFor(pc.connectionId);
            QVariantList tiles;
            constexpr int kMaxSlots = 3;
            const bool overflow = static_cast<int>(items.size()) > kMaxSlots;
            const int directCount = overflow ? (kMaxSlots - 1) : static_cast<int>(items.size());
            for (int i = 0; i < directCount; ++i) {
                const auto& item = items[static_cast<std::size_t>(i)];
                QVariantMap tile;
                tile.insert(QStringLiteral("appId"), item.appId);
                tile.insert(QStringLiteral("name"), localizedLibraryItemName(item));
                tile.insert(QStringLiteral("glyph"), appKindGlyph(item.kind, item.appId));
                tile.insert(QStringLiteral("running"), false);
                tile.insert(QStringLiteral("closing"), false);
                tile.insert(QStringLiteral("selected"),
                            mlOpen && openConn == pc.connectionId && openApp == item.appId);
                tile.insert(QStringLiteral("allApps"), false);
                tile.insert(QStringLiteral("hasArt"), item.hasArt);
                tile.insert(QStringLiteral("artUrl"), item.hasArt ? item.artUrl : QString());
                tiles.push_back(tile);
            }
            if (tiles.isEmpty()) {
                QVariantMap desktopTile;
                desktopTile.insert(QStringLiteral("appId"), pc.moonlightLastAppId.isEmpty()
                                                                ? QStringLiteral("1")
                                                                : pc.moonlightLastAppId);
                desktopTile.insert(QStringLiteral("name"), pc.moonlightLastAppName.isEmpty()
                                                               ? tr("Desktop")
                                                               : pc.moonlightLastAppName);
                desktopTile.insert(QStringLiteral("glyph"), QStringLiteral("app-desktop"));
                desktopTile.insert(QStringLiteral("running"), false);
                desktopTile.insert(QStringLiteral("closing"), false);
                desktopTile.insert(QStringLiteral("selected"),
                                   mlOpen && openConn == pc.connectionId);
                desktopTile.insert(QStringLiteral("allApps"), false);
                tiles.push_back(desktopTile);
            } else if (overflow) {
                QVariantMap allTile;
                allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
                allTile.insert(QStringLiteral("name"), tr("All apps"));
                allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
                allTile.insert(QStringLiteral("running"), false);
                allTile.insert(QStringLiteral("closing"), false);
                allTile.insert(QStringLiteral("selected"), false);
                allTile.insert(QStringLiteral("allApps"), true);
                tiles.push_back(allTile);
            }

            const bool showingHere = mlOpen && openConn == pc.connectionId;
            QVariantMap card;
            card.insert(QStringLiteral("connectionId"), pc.connectionId);
            card.insert(QStringLiteral("name"), pc.name);
            card.insert(QStringLiteral("kindLabel"),
                        moonlightVendorDisplayLabel(pc.moonlightVendor));
            card.insert(QStringLiteral("address"), pc.address);
            card.insert(QStringLiteral("glyphName"), QStringLiteral("satellite"));
            card.insert(QStringLiteral("statusText"),
                        showingHere ? tr("Showing here")
                                    : (pc.moonlightDiscovered ? tr("Ready") : tr("Saved")));
            card.insert(QStringLiteral("statusTone"),
                        showingHere ? QStringLiteral("primary")
                                    : (pc.moonlightDiscovered ? QStringLiteral("success")
                                                              : QStringLiteral("muted")));
            card.insert(QStringLiteral("statusSpinner"), false);
            card.insert(QStringLiteral("tilesEnabled"), true);
            card.insert(QStringLiteral("tiles"), tiles);
            card.insert(QStringLiteral("showSoundHere"), false);
            card.insert(QStringLiteral("soundHereOn"), false);
            card.insert(QStringLiteral("soundHereDisabled"), false);
            card.insert(QStringLiteral("soundOffEverywhere"), false);
            card.insert(QStringLiteral("showStop"), showingHere);
            card.insert(QStringLiteral("actionsEnabled"), showingHere);
            card.insert(QStringLiteral("fixText"), QString());
            card.insert(QStringLiteral("fixAction"), QString());
            card.insert(QStringLiteral("fixFilled"), false);
            card.insert(QStringLiteral("showingHere"), showingHere);
            card.insert(QStringLiteral("canShowHere"), false);
            card.insert(QStringLiteral("canSoundWithScreen"), false);
            card.insert(QStringLiteral("primaryCta"),
                        showingHere ? QStringLiteral("returnToStream") : QStringLiteral("play"));
            card.insert(QStringLiteral("secondaryCta"),
                        showingHere ? QStringLiteral("leaveStream") : QStringLiteral("none"));
            card.insert(QStringLiteral("canJoinStream"), false);
            card.insert(QStringLiteral("canStartNewScreen"), false);
            card.insert(QStringLiteral("canReturnToStream"), showingHere);
            card.insert(QStringLiteral("canLeaveStream"), showingHere);
            card.insert(QStringLiteral("hasOtherViewer"), false);
            card.insert(QStringLiteral("isMoonlight"), true);
            card.insert(QStringLiteral("canWake"), pc.canWake);
            card.insert(QStringLiteral("waking"), pc.waking);
            cards.push_back(card);
            continue;
        }

        if (!dish::screen::shouldShowPlayCard(pc.screenGrantedNow, pc.grantedThisRun,
                                              pc.rememberedGranted)) {
            continue;
        }

        const QList<models::ScreenAppDto>& apps =
            (pc.hasScreenState && !pc.lastState.apps.isEmpty()) ? pc.lastState.apps
                                                                : pc.rememberedApps;
        const auto videoPlace = dish::screen::effectiveVideoOn(pc.snapshot);
        const QString currentAppId = (pc.hasScreenState && pc.lastState.app.has_value() &&
                                      videoPlace != dish::screen::PlaceOn::None)
                                         ? pc.lastState.app->id
                                         : QString();
        const bool showRunningDots =
            pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected ||
            pc.snapshot.connection == dish::screen::PcConnectionIssue::Faltering;

        QVariantList tiles;
        constexpr int kMaxSlots = 3;
        const bool overflow = apps.size() > kMaxSlots;
        const int directCount = overflow ? (kMaxSlots - 1) : static_cast<int>(apps.size());
        for (int i = 0; i < directCount; ++i) {
            const auto& app = apps[i];
            const bool isClosing = pc.closingAppId.has_value() && *pc.closingAppId == app.id;
            QVariantMap tile;
            tile.insert(QStringLiteral("appId"), app.id);
            tile.insert(QStringLiteral("name"), localizedAppName(app));
            tile.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
            tile.insert(QStringLiteral("running"),
                        showRunningDots && !isDesktopAppDto(app) && app.running);
            tile.insert(QStringLiteral("closing"), isClosing);
            tile.insert(QStringLiteral("selected"),
                        !currentAppId.isEmpty() && currentAppId == app.id);
            tile.insert(QStringLiteral("allApps"), false);
            const bool cachedThumb =
                artCache != nullptr &&
                artCache->hasCachedArt(pc.connectionId, app.id, QStringLiteral("cover"));
            tile.insert(QStringLiteral("hasArt"), cachedThumb);
            tile.insert(QStringLiteral("artUrl"),
                        cachedThumb
                            ? artCache->imageUrl(pc.connectionId, app.id, QStringLiteral("cover"))
                            : QString());
            tiles.push_back(tile);
        }
        if (overflow) {
            bool hiddenRunning = false;
            bool hiddenSelected = false;
            for (int i = directCount; i < apps.size(); ++i) {
                if (showRunningDots && !isDesktopAppDto(apps[i]) && apps[i].running) {
                    hiddenRunning = true;
                }
                if (!currentAppId.isEmpty() && currentAppId == apps[i].id) {
                    hiddenSelected = true;
                }
            }
            QVariantMap allTile;
            allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
            allTile.insert(QStringLiteral("name"), tr("All apps"));
            allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
            allTile.insert(QStringLiteral("running"), hiddenRunning);
            allTile.insert(QStringLiteral("closing"), false);
            allTile.insert(QStringLiteral("selected"), hiddenSelected);
            allTile.insert(QStringLiteral("allApps"), true);
            tiles.push_back(allTile);
        }

        bool fixTonal = false;
        const QString fixText = formatFixLabel(pc.playStatus.kind, fixTonal);
        const bool showingHere = satOpen && openConn == pc.connectionId;
        const bool otherOnly = videoPlace == dish::screen::PlaceOn::Other && !showingHere;
        // Law MS-5: NEVER expose bare "Stop" on Home PlayCard when another viewer is watching!
        const bool showStopBtn = pc.playActions.showStop && !otherOnly;
        const QString activeDisplayId =
            QString::fromStdString(reducer::findPrimaryActiveDisplayId(pc.msState));

        QVariantMap card;
        card.insert(QStringLiteral("connectionId"), pc.connectionId);
        card.insert(QStringLiteral("name"), pc.name);
        card.insert(QStringLiteral("kindLabel"), tr("Satellite"));
        card.insert(QStringLiteral("address"), pc.address);
        card.insert(QStringLiteral("glyphName"),
                    pc.live ? QStringLiteral("satellite-connected") : QStringLiteral("satellite"));
        card.insert(QStringLiteral("statusText"), formatStatusText(pc.playStatus));
        card.insert(QStringLiteral("statusTone"), statusToneString(pc.playStatus.markTone));
        card.insert(QStringLiteral("statusSpinner"),
                    pc.playStatus.mark == dish::screen::PlayStatusMark::Spinner);
        card.insert(QStringLiteral("tilesEnabled"), pc.playStatus.tilesEnabled);
        card.insert(QStringLiteral("tiles"), tiles);
        card.insert(QStringLiteral("showSoundHere"), pc.playActions.showSoundHere);
        card.insert(QStringLiteral("soundHereOn"), pc.playActions.soundHereActive);
        card.insert(QStringLiteral("soundHereDisabled"), pc.playActions.soundNotSupported);
        card.insert(QStringLiteral("soundOffEverywhere"), pc.playActions.soundOffEverywhere);
        card.insert(QStringLiteral("showStop"), showStopBtn);
        card.insert(QStringLiteral("actionsEnabled"),
                    (showStopBtn && pc.playActions.stopEnabled) || pc.playActions.soundHereEnabled);
        card.insert(QStringLiteral("fixText"), fixText);
        card.insert(QStringLiteral("fixAction"), formatFixAction(pc.playStatus.kind));
        card.insert(QStringLiteral("fixFilled"), fixTonal);
        card.insert(QStringLiteral("showingHere"), showingHere);
        card.insert(QStringLiteral("canShowHere"),
                    pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected &&
                        pc.snapshot.screenGranted &&
                        (videoPlace == dish::screen::PlaceOn::Other ||
                         videoPlace == dish::screen::PlaceOn::Cast));
        card.insert(QStringLiteral("canSoundWithScreen"),
                    pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected &&
                        pc.playActions.soundOffEverywhere && !pc.playActions.soundNotSupported);
        card.insert(QStringLiteral("videoOn"),
                    pc.hasScreenState ? pc.lastState.video.on : QStringLiteral("none"));
        card.insert(QStringLiteral("castName"), QString::fromStdString(pc.snapshot.videoCastName));
        card.insert(QStringLiteral("castTargetId"),
                    QString::fromStdString(pc.snapshot.videoCastTarget));
        card.insert(QStringLiteral("castSentBySelf"), pc.snapshot.videoCastSentBySelf);
        card.insert(QStringLiteral("castOverlayMode"), pc.castOverlayMode);
        card.insert(QStringLiteral("supportsMultiStream"), pc.supportsMultiStream);
        card.insert(QStringLiteral("activeStreamCount"), static_cast<int>(pc.multiStreams.size()));
        card.insert(QStringLiteral("activeViewerCount"), pc.activeViewerCount);
        card.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);
        card.insert(QStringLiteral("activeDisplayId"), activeDisplayId);
        card.insert(QStringLiteral("primaryCta"), ctaToken(pc.cta.primary));
        card.insert(QStringLiteral("secondaryCta"), ctaToken(pc.cta.secondary));
        card.insert(QStringLiteral("canJoinStream"),
                    pc.cta.primary == reducer::StreamCtaKind::JoinStream ||
                        pc.cta.secondary == reducer::StreamCtaKind::JoinStream);
        card.insert(QStringLiteral("canStartNewScreen"),
                    pc.cta.secondary == reducer::StreamCtaKind::StartNewScreen);
        card.insert(QStringLiteral("canReturnToStream"),
                    pc.cta.primary == reducer::StreamCtaKind::ReturnToStream);
        card.insert(QStringLiteral("canLeaveStream"),
                    pc.cta.secondary == reducer::StreamCtaKind::LeaveStream);
        card.insert(QStringLiteral("isMoonlight"), false);
        card.insert(QStringLiteral("canWake"), pc.canWake);
        card.insert(QStringLiteral("waking"), pc.waking);
        cards.push_back(card);
    }

    return cards;
}

QVariantMap PlayUiController::screenSectionFor(const QString& connectionId) const {
    QVariantMap out;
    if (controller_ == nullptr || connectionId.isEmpty()) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }
    const auto optPc = controller_->pcViewFor(connectionId);
    if (!optPc.has_value()) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }
    const auto& pc = *optPc;
    out.insert(QStringLiteral("visible"), true);

    QString screenWord;
    QString screenHint;
    bool allowed = false;
    switch (pc.grantVerdict) {
    case dish::screen::ScreenGrantVerdict::Allowed:
        screenWord = tr("Allowed");
        allowed = true;
        break;
    case dish::screen::ScreenGrantVerdict::OffOnPc:
        screenWord = tr("Screen off on the PC");
        screenHint = tr("Turn on “Allow screen and sound” in Satellite on the PC.");
        break;
    case dish::screen::ScreenGrantVerdict::NotSupported:
        screenWord = tr("Screen not supported");
        screenHint = tr("Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NotAvailable:
        screenWord = tr("Screen not available");
        screenHint = tr("Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NeedsUpdate:
        screenWord = tr("Needs Satellite %1 or later").arg(proto::kProtocolVersionScreen);
        break;
    case dish::screen::ScreenGrantVerdict::NotConnected:
        screenWord = pc.snapshot.hasPendingStart ? tr("Starting…") : tr("Not available");
        break;
    }

    out.insert(QStringLiteral("allowed"), allowed);
    out.insert(QStringLiteral("tilesEnabled"), pc.playStatus.tilesEnabled);
    out.insert(QStringLiteral("screenWord"), screenWord);
    out.insert(QStringLiteral("screenHint"), screenHint);

    const bool showExtraStatus =
        allowed && pc.playStatus.kind != dish::screen::PlayStatusKind::Ready;
    out.insert(QStringLiteral("statusText"),
               showExtraStatus ? formatStatusText(pc.playStatus) : QString());
    out.insert(QStringLiteral("statusTone"), statusToneString(pc.playStatus.markTone));

    const QList<models::ScreenAppDto>& apps =
        (pc.hasScreenState && !pc.lastState.apps.isEmpty()) ? pc.lastState.apps : pc.rememberedApps;
    const auto videoOn = dish::screen::effectiveVideoOn(pc.snapshot);
    const QString currentAppId = (pc.hasScreenState && pc.lastState.app.has_value() &&
                                  videoOn != dish::screen::PlaceOn::None)
                                     ? pc.lastState.app->id
                                     : QString();
    const QString closingId = pc.closingAppId.value_or(QString());
    const QString stillRunningId = pc.stillRunningAppId.value_or(QString());

    QVariantList appRows;
    for (const auto& app : apps) {
        const bool desk = isDesktopAppDto(app);
        const bool isClosing = !closingId.isEmpty() && closingId == app.id;
        const bool isStillRunning =
            (!stillRunningId.isEmpty() && stillRunningId == app.id) ||
            (app.running && app.closeState == QLatin1String("stillRunning"));
        QVariantMap row;
        row.insert(QStringLiteral("appId"), app.id);
        row.insert(QStringLiteral("name"), localizedAppName(app));
        row.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
        row.insert(QStringLiteral("running"), allowed && !desk && app.running);
        row.insert(QStringLiteral("closing"), isClosing);
        row.insert(QStringLiteral("stillRunning"),
                   allowed && !desk && app.running && isStillRunning);
        row.insert(QStringLiteral("canClose"),
                   allowed && !desk && app.running && !isClosing && !isStillRunning);
        row.insert(QStringLiteral("canForceClose"),
                   allowed && !desk && app.running && isStillRunning);
        row.insert(QStringLiteral("selected"),
                   allowed && !currentAppId.isEmpty() && currentAppId == app.id);
        appRows.push_back(row);
    }
    out.insert(QStringLiteral("apps"), appRows);

    QString currentShowOn = QStringLiteral("none");
    if (videoOn == dish::screen::PlaceOn::Self) {
        currentShowOn = QStringLiteral("self");
    } else if (videoOn == dish::screen::PlaceOn::Other) {
        currentShowOn = QStringLiteral("other");
    } else if (videoOn == dish::screen::PlaceOn::Cast && pc.hasScreenState) {
        currentShowOn = pc.lastState.video.target;
    }
    out.insert(QStringLiteral("currentShowOn"), currentShowOn);
    out.insert(QStringLiteral("castName"), QString::fromStdString(pc.snapshot.videoCastName));
    out.insert(QStringLiteral("castSentBySelf"), pc.snapshot.videoCastSentBySelf);
    out.insert(QStringLiteral("scanningTargets"), pc.scanningTargets);

    QVariantList targetRows;
    for (const auto& t : pc.castTargets.targets) {
        if (t.isAudioOnly()) { continue; }
        QVariantMap trRow;
        trRow.insert(QStringLiteral("id"), t.id);
        trRow.insert(QStringLiteral("name"), t.name);
        trRow.insert(QStringLiteral("model"), t.model);
        trRow.insert(QStringLiteral("kind"), t.kind);
        trRow.insert(QStringLiteral("capabilityTier"), t.capabilityTier);
        if (t.nativeDish.has_value()) {
            trRow.insert(QStringLiteral("hasNativeDish"), true);
            trRow.insert(QStringLiteral("nativeDishDeviceId"), t.nativeDish->deviceId);
            trRow.insert(QStringLiteral("nativeDishName"), t.nativeDish->name);
            trRow.insert(QStringLiteral("nativeDishOnline"), t.nativeDish->online);
            trRow.insert(QStringLiteral("nativeDishPlatform"), t.nativeDish->platform);
        } else {
            trRow.insert(QStringLiteral("hasNativeDish"), false);
        }
        targetRows.push_back(trRow);
    }
    out.insert(QStringLiteral("targets"), targetRows);
    out.insert(QStringLiteral("castOverlayMode"), pc.castOverlayMode);
    out.insert(QStringLiteral("supportsMultiStream"), pc.supportsMultiStream);
    out.insert(QStringLiteral("multiStream"), multiStreamStateFor(connectionId));
    out.insert(QStringLiteral("primaryCta"), ctaToken(pc.cta.primary));
    out.insert(QStringLiteral("secondaryCta"), ctaToken(pc.cta.secondary));
    out.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);

    const bool soundSupported = !pc.snapshot.hostSoundKnown || pc.snapshot.hostSoundSupported;
    out.insert(QStringLiteral("soundSupported"), soundSupported);
    QString currentSound = QStringLiteral("picture");
    if (pc.snapshot.audioRoute == dish::screen::AudioRoute::Off) {
        currentSound = QStringLiteral("none");
    } else if (pc.snapshot.audioRoute == dish::screen::AudioRoute::Device) {
        const auto aOn = dish::screen::effectiveAudioOn(pc.snapshot);
        if (aOn == dish::screen::PlaceOn::Self) {
            currentSound = QStringLiteral("self");
        } else if (aOn == dish::screen::PlaceOn::Other) {
            currentSound = QStringLiteral("other");
        }
    }
    out.insert(QStringLiteral("currentSound"), currentSound);
    out.insert(QStringLiteral("offerSoundHere"), videoOn != dish::screen::PlaceOn::Self);
    out.insert(QStringLiteral("offerSoundOff"), videoOn != dish::screen::PlaceOn::None);

    const bool showingHere = controller_->isSatellitePlayOpen() &&
                             controller_->playSurfaceConnectionId() == connectionId;
    out.insert(QStringLiteral("showingHere"), showingHere);
    out.insert(QStringLiteral("pictureStats"), showingHere ? playSurfaceStats() : QString());

    const auto pipeDec = controller_->hostPipelineFor(connectionId);
    out.insert(QStringLiteral("hostPipelineVisible"), pipeDec.visible);
    out.insert(QStringLiteral("hostPipelineDisplay"), pipelineDisplayToken(pipeDec.displayKind));
    out.insert(QStringLiteral("hostPipelineHdr"), pipelineDynamicRangeToken(pipeDec.dynamicRange));
    out.insert(QStringLiteral("hostPipelineSound"), pipelineSoundToken(pipeDec.soundKind));
    out.insert(QStringLiteral("hostPipelineSoftwareEncoder"), pipeDec.softwareEncoder);
    return out;
}

} // namespace dish::qml
