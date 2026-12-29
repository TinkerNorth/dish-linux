// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CaptureModeCoordinator.h"
#include "fakes/FakeClock.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("CaptureModeCoordinator filters remap inputs and completes 20-poll HID capture over "
          "ManualScheduler",
          "[composer][capture]") {
    FakeClock clock(5'000);
    ManualScheduler scheduler(&clock);

    bool bridgeCapture = false;
    bool armed = false;
    std::vector<dish::diagnostics::CapturedReport> reports;
    dish::source::usb::UsbDeviceInfo dev;
    dev.vendorId = 0x054C;
    dev.productId = 0x0CE6;
    bool devLive = true;

    CaptureModeCoordinator::Callbacks cbs;
    cbs.setInputCaptureEnabled = [&](bool en) { bridgeCapture = en; };
    cbs.armDirectCapture = [&](const QString&) {
        armed = true;
        return true;
    };
    cbs.directCapturedReports = [&](const QString&) { return reports; };
    cbs.directDeviceFor = [&](const QString&) -> std::optional<dish::source::usb::UsbDeviceInfo> {
        return devLive ? std::optional<dish::source::usb::UsbDeviceInfo>(dev) : std::nullopt;
    };
    cbs.nowWallMs = [] { return 1'700'000'000'000LL; };

    CaptureModeCoordinator coord(cbs, &scheduler);

    // 1. Raw input capture filters strictly to the armed slot.
    QString capturedSlot;
    int capturedIdx = -1;
    QObject::connect(&coord, &CaptureModeCoordinator::rawInputCaptured,
                     [&](const QString& s, int, int idx, int) {
                         capturedSlot = s;
                         capturedIdx = idx;
                     });
    coord.startInputCapture(QStringLiteral("sdl:2"));
    CHECK(bridgeCapture);
    CHECK(coord.isInputCapturing());
    coord.onRawJoystickInput(QStringLiteral("sdl:1"), 1, 3, 1);
    CHECK(capturedSlot.isEmpty());
    coord.onRawJoystickInput(QStringLiteral("sdl:2"), 1, 7, 1);
    CHECK(capturedSlot == QStringLiteral("sdl:2"));
    CHECK(capturedIdx == 7);
    coord.stopInputCapture();
    CHECK_FALSE(bridgeCapture);
    CHECK_FALSE(coord.isInputCapturing());

    // 2. Direct HID report capture finishes deterministically once 20 polls elapse.
    dish::diagnostics::CapturedReport sample{};
    sample.bytes = {0x01U, 0x80U, 0x80U};
    reports.push_back(sample);

    REQUIRE(coord.startControllerCapture(QStringLiteral("usb:054c:0ce6:0")));
    CHECK(armed);
    CHECK(coord.controllerCaptureProgress() == dish::diagnostics::CaptureProgress::Capturing);

    for (int i = 0; i < CaptureModeCoordinator::kCapturePolls; ++i) {
        scheduler.advanceAndRun(CaptureModeCoordinator::kCapturePollMs);
    }
    CHECK(coord.controllerCaptureProgress() == dish::diagnostics::CaptureProgress::Captured);
    CHECK(scheduler.pendingCount() == 0U);
    CHECK(coord.captureJsonFor(QStringLiteral("usb:054c:0ce6:0"), QStringLiteral("usb:054c:0ce6:0"))
              .has_value());
    CHECK_FALSE(coord.captureJsonFor(QStringLiteral("usb:054c:0ce6:0"), QStringLiteral("other"))
                    .has_value());
}
