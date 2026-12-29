// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayOverlayController.h"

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

} // namespace

PlayOverlayController::PlayOverlayController(QObject* parent) : QObject(parent) {}

QString PlayOverlayController::activeSubDrawer() const {
    return subDrawerToken(overlayStack_.activeSubDrawer());
}

QString PlayOverlayController::activeConfirm() const {
    return confirmToken(overlayStack_.activeConfirm());
}

QString PlayOverlayController::pendingOverlayFocus() const {
    return controlTokenString(overlayStack_.pendingOverlayFocus);
}

void PlayOverlayController::applyOverlayState(const reducer::PlayOverlayStackState& next) {
    const bool focusVideo = next.focusRootVideo;
    reducer::PlayOverlayStackState stored = next;
    stored.focusRootVideo = false;
    if (stored != overlayStack_) {
        overlayStack_ = stored;
        Q_EMIT overlayStackChanged();
    }
    if (focusVideo) { Q_EMIT focusRootVideoRequested(); }
}

void PlayOverlayController::summonOverlay(const QString& focusControl) {
    applyOverlayState(reducer::summonPlayOverlay(overlayStack_, parseControlToken(focusControl)));
}

void PlayOverlayController::openSubDrawer(const QString& drawer, const QString& openerControl) {
    applyOverlayState(reducer::openPlaySubDrawer(overlayStack_, parseSubDrawerToken(drawer),
                                                 parseControlToken(openerControl)));
}

void PlayOverlayController::openConfirm(const QString& confirm, const QString& openerControl) {
    applyOverlayState(reducer::openPlayConfirm(overlayStack_, parseConfirmToken(confirm),
                                               parseControlToken(openerControl)));
}

void PlayOverlayController::setSpecialKeysMenuOpen(bool open) {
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

void PlayOverlayController::toggleChromeChord() {
    applyOverlayState(reducer::togglePlayChromeChord(overlayStack_));
}

QString PlayOverlayController::handleBack(const QString& source, bool isFullScreen) {
    const auto step = reducer::handlePlayBack(overlayStack_, parseBackSource(source), isFullScreen);
    applyOverlayState(step.next);
    return backEffectToken(step.effect);
}

QString PlayOverlayController::handlePictureClick(bool pointerLocked) {
    const auto step = reducer::handlePlayPictureClick(overlayStack_, pointerLocked);
    applyOverlayState(step.next);
    return backEffectToken(step.effect);
}

void PlayOverlayController::dismissAll(bool focusVideo) {
    applyOverlayState(reducer::resetPlayOverlayStack(focusVideo));
}

QString PlayOverlayController::consumePendingOverlayFocus() {
    const QString tok = controlTokenString(overlayStack_.pendingOverlayFocus);
    if (overlayStack_.pendingOverlayFocus != reducer::OverlayControlToken::None) {
        overlayStack_.pendingOverlayFocus = reducer::OverlayControlToken::None;
        Q_EMIT overlayStackChanged();
    }
    return tok;
}

} // namespace dish::qml
