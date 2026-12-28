// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tests for:
//   - Linux evdev scancode -> USB HID & Win32 VK translation (ISO/DE/FR,
//     Numpad, F13-F24, distinct Left/Right modifiers)
//   - LinuxPointerLock wl_fixed_t conversion & sub-pixel residual accumulator
//   - SecretServiceStore PromptCompletionReceiver dismissed vs accepted

#include <catch2/catch_test_macros.hpp>

#include "core/input/DesktopInputMap.h"
#include "source/input/LinuxPointerLock.h"
#include "source/system/SecretServiceStore.h"

#include <QDBusVariant>

TEST_CASE("DesktopInputMap translates Linux evdev scancodes independently of layout",
          "[input][evdev][d99]") {
    using namespace dish::input;

    // Direct Linux evdev keycodes (KEY_*) AND XKB nativeScanCode = evdev + 8.
    // Physical 'Z'/'Y' key (evdev KEY_Y = 21 -> XKB 29) always maps to HID 0x1C ('Y').
    const auto physY = mapEvdevKeycodeToDesktopKey(21U);
    CHECK(physY.hidUsage == 0x1CU);
    CHECK(physY.winVk == 0x59U);
    const auto xkbY = mapQtKeyToDesktopKey(0, 21U + 8U);
    CHECK(xkbY.hidUsage == 0x1CU);

    // ISO 102nd key (evdev KEY_102ND = 86 -> XKB 94) -> HID 0x64 (Non-US \ and |).
    CHECK(mapEvdevKeycodeToDesktopKey(86U).hidUsage == 0x64U);
    CHECK(mapQtKeyToDesktopKey(0, 86U + 8U).hidUsage == 0x64U);

    // Distinct Left vs Right Shift / Ctrl / Alt / Meta
    const auto lShift = mapEvdevKeycodeToDesktopKey(42U);
    const auto rShift = mapEvdevKeycodeToDesktopKey(54U);
    CHECK(lShift.hidUsage == 0xE1U);
    CHECK(rShift.hidUsage == 0xE5U);
    CHECK(lShift.winVk == 0xA0U);
    CHECK(rShift.winVk == 0xA1U);

    const auto lCtrl = mapEvdevKeycodeToDesktopKey(29U);
    const auto rCtrl = mapEvdevKeycodeToDesktopKey(97U);
    CHECK(lCtrl.hidUsage == 0xE0U);
    CHECK(rCtrl.hidUsage == 0xE4U);

    const auto lAlt = mapEvdevKeycodeToDesktopKey(56U);
    const auto rAlt = mapEvdevKeycodeToDesktopKey(100U);
    CHECK(lAlt.hidUsage == 0xE2U);
    CHECK(rAlt.hidUsage == 0xE6U);

    // Numpad digits & Enter + F13..F24
    CHECK(mapEvdevKeycodeToDesktopKey(79U).hidUsage == 0x59U);  // KP1
    CHECK(mapEvdevKeycodeToDesktopKey(96U).hidUsage == 0x58U);  // KPENTER
    CHECK(mapEvdevKeycodeToDesktopKey(183U).hidUsage == 0x68U); // F13
    CHECK(mapEvdevKeycodeToDesktopKey(194U).hidUsage == 0x73U); // F24

    // Invalid/zero scancode falls back cleanly to 0.
    CHECK(mapEvdevKeycodeToDesktopKey(0U).hidUsage == 0U);
    CHECK(mapQtKeyToDesktopKey(0, 7U).hidUsage == 0U);
}

TEST_CASE("LinuxPointerLock wlFixedToDouble and sub-pixel accumulator preserve slow motion",
          "[input][pointerlock]") {
    using namespace dish::source::input;

    CHECK(wlFixedToDouble(256) == 1.0);
    CHECK(wlFixedToDouble(-128) == -0.5);
    CHECK(wlFixedToDouble(64) == 0.25);

    RelativeMotionAccumulator acc{};
    int dx = 0;
    int dy = 0;
    CHECK_FALSE(acc.accumulate(0.4, -0.4, dx, dy));
    CHECK_FALSE(acc.accumulate(0.4, -0.4, dx, dy));
    CHECK(acc.accumulate(0.4, -0.4, dx, dy));
    CHECK(dx == 1);
    CHECK(dy == -1);
    // Residual 0.2 / -0.2 preserved for next sample.
    CHECK_FALSE(acc.accumulate(0.2, -0.2, dx, dy));
    CHECK(acc.accumulate(0.7, -0.7, dx, dy));
    CHECK(dx == 1);
    CHECK(dy == -1);
}

TEST_CASE("SecretServiceStore PromptCompletionReceiver distinguishes cancel from accept",
          "[system][keyring]") {
    dish::source::detail::PromptCompletionReceiver cancelled;
    CHECK_FALSE(cancelled.completed());
    CHECK_FALSE(cancelled.accepted());
    cancelled.onCompleted(/*dismissed=*/true, QDBusVariant(QVariant()));
    CHECK(cancelled.completed());
    CHECK(cancelled.dismissed());
    CHECK_FALSE(cancelled.accepted());

    dish::source::detail::PromptCompletionReceiver accepted;
    accepted.onCompleted(/*dismissed=*/false, QDBusVariant(QVariant(42)));
    CHECK(accepted.completed());
    CHECK_FALSE(accepted.dismissed());
    CHECK(accepted.accepted());
    CHECK(accepted.result().toInt() == 42);
}
