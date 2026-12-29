// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ApplyBindingViewModel.h"

namespace dish::qml {

namespace {

QString applyStepToken(reducer::ApplyStepState s) {
    switch (s) {
    case reducer::ApplyStepState::Pending:
        return QStringLiteral("pending");
    case reducer::ApplyStepState::Active:
        return QStringLiteral("active");
    case reducer::ApplyStepState::Done:
        return QStringLiteral("done");
    case reducer::ApplyStepState::Failed:
        return QStringLiteral("failed");
    case reducer::ApplyStepState::Skipped:
        return QStringLiteral("skipped");
    }
    return {};
}

} // namespace

ApplyBindingViewModel::ApplyBindingViewModel(composer::ApplyBindingCoordinator* coordinator,
                                             QObject* parent)
    : QObject(parent), coordinator_(coordinator) {
    if (coordinator_ != nullptr) {
        QObject::connect(coordinator_, &composer::ApplyBindingCoordinator::applyChanged, this,
                         &ApplyBindingViewModel::applyChanged);
        QObject::connect(coordinator_, &composer::ApplyBindingCoordinator::applyFinished, this,
                         &ApplyBindingViewModel::applyFinished);
    }
}

bool ApplyBindingViewModel::applyInFlight() const {
    return coordinator_ != nullptr && coordinator_->inFlight();
}

QString ApplyBindingViewModel::applyConnectionState() const {
    return coordinator_ != nullptr ? applyStepToken(coordinator_->state().connection)
                                   : QStringLiteral("pending");
}

QString ApplyBindingViewModel::applyDestinationState() const {
    return coordinator_ != nullptr ? applyStepToken(coordinator_->state().destination)
                                   : QStringLiteral("pending");
}

int ApplyBindingViewModel::applyElapsedMs() const {
    return coordinator_ != nullptr ? coordinator_->state().elapsedMsOnStep : 0;
}

bool ApplyBindingViewModel::applyCancellable() const {
    return coordinator_ != nullptr && coordinator_->cancellable();
}

void ApplyBindingViewModel::applyBinding(const QString& slotId, const QString& connectionId,
                                         int type, const QString& desiredPath, bool motionOn,
                                         bool rumbleOn, int touchpadMode, bool micOn,
                                         bool speakerOn) {
    if (coordinator_ == nullptr) { return; }
    coordinator_->start(composer::ApplyBindingDraft{slotId, connectionId, type, desiredPath,
                                                    motionOn, rumbleOn, touchpadMode, micOn,
                                                    speakerOn});
}

void ApplyBindingViewModel::cancelApply() {
    if (coordinator_ != nullptr) { coordinator_->cancel(); }
}

} // namespace dish::qml
