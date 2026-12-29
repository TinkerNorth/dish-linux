// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CaptureModeCoordinator.h"

#include "source/diagnostics/DiagnosticsBundleJson.h"

#include <QDateTime>

#include <utility>

namespace dish::composer {

CaptureModeCoordinator::CaptureModeCoordinator(Callbacks callbacks,
                                               ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), callbacks_(std::move(callbacks)),
      scheduler_(scheduler != nullptr ? scheduler : &defaultScheduler_) {}

CaptureModeCoordinator::~CaptureModeCoordinator() {
    stopCaptureTimer();
    callbacks_ = {};
}

void CaptureModeCoordinator::stopCaptureTimer() {
    if (scheduler_ != nullptr && captureTimer_.valid()) {
        scheduler_->cancel(captureTimer_);
        captureTimer_ = {};
    }
}

void CaptureModeCoordinator::startInputCapture(const QString& slotId) {
    capturingSlotId_ = slotId;
    if (callbacks_.setInputCaptureEnabled) { callbacks_.setInputCaptureEnabled(true); }
    Q_EMIT inputCaptureStateChanged();
}

void CaptureModeCoordinator::stopInputCapture() {
    capturingSlotId_.clear();
    if (callbacks_.setInputCaptureEnabled) { callbacks_.setInputCaptureEnabled(false); }
    Q_EMIT inputCaptureStateChanged();
}

void CaptureModeCoordinator::onRawJoystickInput(const QString& deviceId, int kind, int index,
                                                int value) {
    if (capturingSlotId_.isEmpty() || deviceId != capturingSlotId_) { return; }
    Q_EMIT rawInputCaptured(capturingSlotId_, kind, index, value);
}

bool CaptureModeCoordinator::startControllerCapture(const QString& slotId) {
    const bool running = captureProgress_ == diagnostics::CaptureProgress::Capturing;
    if (running || !callbacks_.armDirectCapture || !callbacks_.armDirectCapture(slotId)) {
        return false;
    }
    captureSlotId_ = slotId;
    capturePolls_ = 0;
    captureProgress_ = diagnostics::CaptureProgress::Capturing;
    stopCaptureTimer();
    captureTimer_ = scheduler_->scheduleRepeating(kCapturePollMs, [this] { onCaptureTick(); });
    Q_EMIT controllerCaptureChanged();
    return true;
}

std::optional<std::string>
CaptureModeCoordinator::captureJsonFor(const QString& slotId, const QString& reportSlotId) const {
    if (reportSlotId.isEmpty() || slotId != reportSlotId) { return std::nullopt; }
    const auto it = captures_.find(slotId);
    if (it == captures_.end()) { return std::nullopt; }
    return diagnostics::captureJsonText(it->second.hardware, it->second.reports);
}

void CaptureModeCoordinator::onCaptureTick() {
    ++capturePolls_;
    const std::size_t kept = callbacks_.directCapturedReports
                                 ? callbacks_.directCapturedReports(captureSlotId_).size()
                                 : 0U;
    const bool live =
        callbacks_.directDeviceFor && callbacks_.directDeviceFor(captureSlotId_).has_value();
    const diagnostics::CaptureProgress progress =
        diagnostics::captureProgress(kept, capturePolls_, kCapturePolls, live);
    if (progress == diagnostics::CaptureProgress::Capturing) { return; }
    finishCapture(progress);
}

void CaptureModeCoordinator::finishCapture(diagnostics::CaptureProgress progress) {
    stopCaptureTimer();
    captureProgress_ = progress;
    const auto device =
        callbacks_.directDeviceFor ? callbacks_.directDeviceFor(captureSlotId_) : std::nullopt;
    if (progress == diagnostics::CaptureProgress::Captured && device.has_value() &&
        callbacks_.directCapturedReports) {
        const std::int64_t wallMs =
            callbacks_.nowWallMs ? callbacks_.nowWallMs() : QDateTime::currentMSecsSinceEpoch();
        captures_[captureSlotId_] = StoredCapture{
            device->hardware,
            diagnostics::restReportsOf(callbacks_.directCapturedReports(captureSlotId_),
                                       diagnostics::captureClockMs(), wallMs)};
    } else {
        captures_.erase(captureSlotId_);
        captureProgress_ = diagnostics::CaptureProgress::Failed;
    }
    Q_EMIT controllerCaptureChanged();
}

} // namespace dish::composer
