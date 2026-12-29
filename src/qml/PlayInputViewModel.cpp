// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayInputViewModel.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QWindow>

#include <cstdint>
#include <utility>

namespace dish::qml {

PlayInputViewModel::PlayInputViewModel(composer::InputOwnershipCoordinator* input,
                                       std::function<void()> onOwnershipChanged, QObject* parent)
    : QObject(parent), input_(input), onOwnershipChanged_(std::move(onOwnershipChanged)),
      pointerLock_(this) {
    pointerLock_.setRelativeDeltaHandler([this](int dx, int dy) {
        if (input_ != nullptr) {
            input_->sendPlayPointerRel(dx, dy, 0U, 0, 0, /*includeButtons=*/false);
        }
    });
    QObject::connect(&pointerLock_, &source::LinuxPointerLock::lockedChanged, this,
                     [this](bool) { Q_EMIT pointerLockedChanged(); });
}

QString PlayInputViewModel::playInputMode() const {
    if (inputModeOverride_.has_value()) { return *inputModeOverride_; }
    return input_ != nullptr ? input_->playInputMode() : QStringLiteral("game");
}

void PlayInputViewModel::setPointerLockedForTest(bool locked) {
    if (pointerLockedOverride_ == locked) { return; }
    pointerLockedOverride_ = locked;
    Q_EMIT pointerLockedChanged();
}

void PlayInputViewModel::setInputModeForTest(const QString& mode) {
    if (inputModeOverride_ == mode) { return; }
    inputModeOverride_ = mode;
    Q_EMIT playInputModeChanged();
}

void PlayInputViewModel::setPlayInputMode(const QString& mode) {
    if (input_ != nullptr) {
        input_->setPlayInputMode(mode, true);
        if (onOwnershipChanged_) { onOwnershipChanged_(); }
        Q_EMIT playInputModeChanged();
    }
}

void PlayInputViewModel::clearTestOverrides() {
    const bool hadLock = pointerLockedOverride_.has_value();
    const bool hadMode = inputModeOverride_.has_value();
    pointerLockedOverride_.reset();
    inputModeOverride_.reset();
    if (hadLock) { Q_EMIT pointerLockedChanged(); }
    if (hadMode) { Q_EMIT playInputModeChanged(); }
}

void PlayInputViewModel::releaseIfLocked() {
    if (pointerLockedOverride_.value_or(false)) {
        pointerLockedOverride_ = false;
        Q_EMIT pointerLockedChanged();
    }
    if (pointerLock_.isLocked()) { pointerLock_.release(); }
}

bool PlayInputViewModel::togglePlayPointerLock(QObject* windowObj) {
    if (pointerLockedOverride_.has_value()) {
        pointerLockedOverride_ = !*pointerLockedOverride_;
        Q_EMIT pointerLockedChanged();
        return *pointerLockedOverride_;
    }
    if (pointerLock_.isLocked()) {
        pointerLock_.release();
        return false;
    }
    auto* window = qobject_cast<QWindow*>(windowObj);
    if (window == nullptr) { return false; }
    return pointerLock_.acquire(window);
}

void PlayInputViewModel::releasePlayPointerLock() { releaseIfLocked(); }

void PlayInputViewModel::togglePlayInputMode() {
    if (inputModeOverride_.has_value()) {
        inputModeOverride_ = (*inputModeOverride_ == QLatin1String("desktop"))
                                 ? QStringLiteral("game")
                                 : QStringLiteral("desktop");
        Q_EMIT playInputModeChanged();
        return;
    }
    if (input_ != nullptr) {
        input_->togglePlayInputMode();
        if (onOwnershipChanged_) { onOwnershipChanged_(); }
        Q_EMIT playInputModeChanged();
    }
}

void PlayInputViewModel::sendPlayKeyEvent(int qtKey, int qtModifiers, bool pressed, bool autoRepeat,
                                          int nativeScanCode) {
    if (input_ == nullptr) { return; }
    const auto scan = nativeScanCode > 0 ? static_cast<std::uint32_t>(nativeScanCode) : 0U;
    input_->sendPlayKeyEvent(qtKey, static_cast<std::uint32_t>(qtModifiers), pressed, autoRepeat,
                             scan);
}

void PlayInputViewModel::sendPlayTextCommit(const QString& text) {
    if (input_ != nullptr) { input_->sendPlayTextCommit(text); }
}

void PlayInputViewModel::sendPlayClipboard() {
    if (input_ == nullptr) { return; }
    const auto* clipboard = QGuiApplication::clipboard();
    if (clipboard == nullptr) { return; }
    const QString text = clipboard->text();
    if (!text.isEmpty()) { input_->sendPlayClipboard(text); }
}

void PlayInputViewModel::sendPlayPointerAbs(double normX, double normY, int buttons, int wheelV,
                                            int wheelH) {
    if (input_ != nullptr) {
        input_->sendPlayPointerAbs(normX, normY, static_cast<std::uint8_t>(buttons), wheelV,
                                   wheelH);
    }
}

void PlayInputViewModel::sendPlayPointerRel(int dx, int dy, int buttons, int wheelV, int wheelH) {
    if (input_ != nullptr) {
        input_->sendPlayPointerRel(dx, dy, static_cast<std::uint8_t>(buttons), wheelV, wheelH);
    }
}

void PlayInputViewModel::sendPlayMouseButton(int buttonMask, bool pressed, int moonlightBtn) {
    if (input_ != nullptr) {
        input_->sendPlayMouseButton(static_cast<std::uint8_t>(buttonMask), pressed, moonlightBtn);
    }
}

void PlayInputViewModel::sendPlaySpecialKey(const QString& chordId) {
    if (input_ != nullptr) { input_->sendPlaySpecialKey(chordId); }
}

void PlayInputViewModel::sendPlayGuideButton(const QString& connectionId) {
    if (input_ != nullptr) { input_->sendPlayGuideButton(connectionId); }
}

void PlayInputViewModel::releaseAllPlayKeys() {
    if (input_ != nullptr) { input_->releaseAllPlayKeys(); }
}

} // namespace dish::qml
