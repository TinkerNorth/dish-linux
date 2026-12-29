// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt/SDL-free virtual/loopback controller exclusion & raw-joystick
// capability floor (DESK-EDGE-01..03, ERR-WIRE-14).
//
// CRITICAL (ERR-WIRE-14): NEVER put "Steam Virtual Gamepad" (28DE:11FF) in any
// unconditional reject list! Inside SteamOS Gamescope, 28DE:11FF carries the
// Steam Deck's built-in controls whenever physical Neptune (28DE:1205) is not
// directly opened by Dish.

#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::input {

inline constexpr int kValveVendorId = 0x28DE;
inline constexpr int kSteamVirtualGamepadPid = 0x11FF;
inline constexpr int kSteamDeckNeptunePid = 0x1205;

inline std::string asciiLowerView(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline bool startsWithCaseInsensitive(std::string_view haystack, std::string_view prefix) {
    if (haystack.size() < prefix.size()) { return false; }
    for (std::size_t i = 0U; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(haystack[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

inline bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) { return true; }
    if (haystack.size() < needle.size()) { return false; }
    const std::string h = asciiLowerView(haystack);
    const std::string n = asciiLowerView(needle);
    return h.find(n) != std::string::npos;
}

// Unconditional loopback / virtual driver names.
// Deliberately EXCLUDES "Steam Virtual Gamepad" (handled conditionally by ERR-WIRE-14).
inline bool isLoopbackOrVirtualPadName(std::string_view name) {
    if (name.empty()) { return false; }
    return startsWithCaseInsensitive(name, "Dish ") ||
           startsWithCaseInsensitive(name, "Satellite Virtual ") ||
           containsCaseInsensitive(name, "vJoy") || containsCaseInsensitive(name, "ViGEm") ||
           containsCaseInsensitive(name, "HIDMaestro");
}

inline bool isSteamVirtualGamepad(int vid, int pid, std::string_view name) {
    if (vid == kValveVendorId && pid == kSteamVirtualGamepadPid) { return true; }
    return containsCaseInsensitive(name, "Steam Virtual Gamepad");
}

// ERR-WIRE-14 Linux policy for Valve 28DE:11FF ("Steam Virtual Gamepad"):
// - Inside Gamescope: ALLOW whenever physical Neptune (28DE:1205) is NOT open in Dish
//   (even if an external Bluetooth/USB pad is connected!).
// - Outside Gamescope: suppress ONLY when any physical pad is already open in Dish.
inline bool shouldAllowSteamVirtualGamepad(bool insideGamescope, bool neptune28de1205Open,
                                           bool anyPhysicalPadOpen) noexcept {
    if (insideGamescope) { return !neptune28de1205Open; }
    return !anyPhysicalPadOpen;
}

inline bool isVirtualLinuxPhys(std::string_view phys) {
    if (phys.empty()) { return false; }
    return startsWithCaseInsensitive(phys, "satellite/virt-pad-") ||
           startsWithCaseInsensitive(phys, "satellite/") || startsWithCaseInsensitive(phys, "uhid");
}

inline bool isVirtualHidrawDevice(bool hasUsbDeviceAncestor, std::string_view phys,
                                  std::string_view name = {}) {
    if (!hasUsbDeviceAncestor) { return true; }
    if (isVirtualLinuxPhys(phys)) { return true; }
    if (isLoopbackOrVirtualPadName(name)) { return true; }
    return false;
}

inline bool isNonGamepadPeripheralName(std::string_view name) {
    if (name.empty()) { return false; }
    return containsCaseInsensitive(name, "accelerometer") ||
           containsCaseInsensitive(name, "gyroscope") ||
           containsCaseInsensitive(name, "touchpad") || containsCaseInsensitive(name, "hdmi-cec") ||
           containsCaseInsensitive(name, "cec ") || containsCaseInsensitive(name, "ir remote") ||
           containsCaseInsensitive(name, "motion sensors");
}

// Raw SDL joystick fallback capability floor (DESK-EDGE-03):
// Requires >= 4 buttons and (>= 2 axes OR >= 1 hat), excluding sensors/touchpads/CEC.
inline bool meetsRawJoystickCapabilityFloor(int buttons, int axes, int hats,
                                            bool isSensorOrTouchpad = false,
                                            std::string_view name = {}) {
    if (isSensorOrTouchpad || isNonGamepadPeripheralName(name)) { return false; }
    return buttons >= 4 && (axes >= 2 || hats >= 1);
}

} // namespace dish::input
