// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/input/VirtualPadFilter.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::input;

TEST_CASE("VirtualPadFilter: rejects loopback/virtual pads & enforces ERR-WIRE-14 Steam Deck "
          "28DE:11FF safety",
          "[input][virtual-pad][regression]") {
    CHECK(isLoopbackOrVirtualPadName("Satellite Virtual Xbox 360"));
    CHECK(isLoopbackOrVirtualPadName("Dish Virtual DualSense"));
    CHECK(isLoopbackOrVirtualPadName("vJoy Device"));
    CHECK(isLoopbackOrVirtualPadName("ViGEm Bus Controller"));
    CHECK_FALSE(isLoopbackOrVirtualPadName("Sony DualSense Wireless Controller"));

    // CRITICAL (ERR-WIRE-14): "Steam Virtual Gamepad" MUST NOT be in unconditional reject list!
    CHECK_FALSE(isLoopbackOrVirtualPadName("Steam Virtual Gamepad"));
    CHECK(isSteamVirtualGamepad(kValveVendorId, kSteamVirtualGamepadPid, "Microsoft X-Box 360"));
    CHECK(isSteamVirtualGamepad(0x0000, 0x0000, "Steam Virtual Gamepad"));

    // Inside Gamescope: ALWAYS allow 28DE:11FF when Neptune 28DE:1205 is NOT open, even if an
    // external Bluetooth/USB controller is attached!
    CHECK(shouldAllowSteamVirtualGamepad(/*insideGamescope=*/true,
                                         /*neptune28de1205Open=*/false,
                                         /*anyPhysicalPadOpen=*/true));
    CHECK(shouldAllowSteamVirtualGamepad(true, false, false));
    // Suppress 28DE:11FF when physical Neptune 28DE:1205 IS already open directly.
    CHECK_FALSE(shouldAllowSteamVirtualGamepad(true, true, true));

    // Outside Gamescope: suppress only when a real physical pad is open.
    CHECK_FALSE(shouldAllowSteamVirtualGamepad(false, false, true));
    CHECK(shouldAllowSteamVirtualGamepad(false, false, false));

    // Hidraw sysfs / phys filter.
    CHECK(isVirtualHidrawDevice(/*hasUsbDeviceAncestor=*/false, "usb-0000:00:14.0-1", "Xbox"));
    CHECK(isVirtualHidrawDevice(true, "satellite/virt-pad-0", "DualSense"));
    CHECK(isVirtualHidrawDevice(true, "uhid", "DualSense"));
    CHECK_FALSE(isVirtualHidrawDevice(true, "usb-0000:00:14.0-1/input0", "DualSense"));

    // Raw joystick capability floor (DESK-EDGE-03).
    CHECK(meetsRawJoystickCapabilityFloor(10, 4, 1, false, "Generic USB Gamepad"));
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(2, 2, 0, false, "Tiny Pedal"));
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(8, 3, 0, false, "ThinkPad Accelerometer"));
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(12, 6, 1, true, "DualSense Touchpad"));
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(8, 2, 0, false, "HDMI-CEC Receiver"));
}
