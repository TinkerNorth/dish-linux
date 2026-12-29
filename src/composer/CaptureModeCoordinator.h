// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns raw joystick remap input capture filtering and the 20-poll Direct USB
// HID report capture workflow over ports::ITimerScheduler.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "composer/QtTimerScheduler.h"
#include "core/diagnostics/Json.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/ports/IClock.h"
#include "source/usb/UsbDeviceGateway.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace dish::composer {

class CaptureModeCoordinator : public QObject {
    Q_OBJECT

  public:
    static constexpr int kCapturePollMs = 100;
    static constexpr int kCapturePolls = 20;

    struct StoredCapture {
        diagnostics::UsbHardwareFacts hardware;
        std::vector<diagnostics::RestReport> reports;
    };

    struct Callbacks {
        std::function<void(bool enabled)> setInputCaptureEnabled;
        std::function<bool(const QString& slotId)> armDirectCapture;
        std::function<std::vector<diagnostics::CapturedReport>(const QString& slotId)>
            directCapturedReports;
        std::function<std::optional<source::usb::UsbDeviceInfo>(const QString& slotId)>
            directDeviceFor;
        std::function<std::int64_t()> nowWallMs;
    };

    explicit CaptureModeCoordinator(Callbacks callbacks = {},
                                    ports::ITimerScheduler* scheduler = nullptr,
                                    QObject* parent = nullptr);
    ~CaptureModeCoordinator() override;

    CaptureModeCoordinator(const CaptureModeCoordinator&) = delete;
    CaptureModeCoordinator& operator=(const CaptureModeCoordinator&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    void clearCallbacks() noexcept { callbacks_ = {}; }

    // Raw joystick remap input capture.
    void startInputCapture(const QString& slotId);
    void stopInputCapture();
    bool isInputCapturing() const noexcept { return !capturingSlotId_.isEmpty(); }
    QString capturingSlotId() const { return capturingSlotId_; }
    void onRawJoystickInput(const QString& deviceId, int kind, int index, int value);

    // Direct USB HID report capture for support reports.
    bool startControllerCapture(const QString& slotId);
    QString controllerCaptureSlotId() const { return captureSlotId_; }
    std::optional<diagnostics::CaptureProgress> controllerCaptureProgress() const noexcept {
        return captureProgress_;
    }
    std::optional<diagnostics::Json> captureJsonFor(const QString& slotId,
                                                    const QString& reportSlotId) const;

  Q_SIGNALS:
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);
    void inputCaptureStateChanged();
    void controllerCaptureChanged();

  private:
    void onCaptureTick();
    void finishCapture(diagnostics::CaptureProgress progress);
    void stopCaptureTimer();

    Callbacks callbacks_;
    QtTimerScheduler defaultScheduler_;
    ports::ITimerScheduler* scheduler_ = nullptr;

    QString capturingSlotId_;

    ports::TimerHandle captureTimer_{};
    QString captureSlotId_;
    int capturePolls_ = 0;
    std::optional<diagnostics::CaptureProgress> captureProgress_;
    std::map<QString, StoredCapture> captures_;
};

} // namespace dish::composer
