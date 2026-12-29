// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 single truth for gamepad ownership between Remote Stream,
// Play Chrome UI, Desktop Virtual Mouse, and Handheld AppShell UI (D-113,
// LH-XPLAT-02..07, DESK-EDGE-05).

#pragma once

#include <cstdint>

namespace dish::reducer {

enum class GamepadOwnershipMode : std::uint8_t {
    RemoteActive = 0,
    RemotePausedForOverlay,
    RemotePausedForDesktopMouse,
    HandheldShellUi,
    DesktopShellIdle,
    DiagnosticsPassThrough,
};

struct GamepadOwnershipInputs {
    bool handheldMode = false;
    bool mainWindowFocused = false;
    bool playSurfaceOpen = false;
    bool playChromeInteractive = false;
    bool playDesktopInputMode = false;
    bool hasLiveSatelliteBinding = false;
    bool onInputDiagnosticsOrRemap = false;

    bool operator==(const GamepadOwnershipInputs&) const = default;
};

struct GamepadOwnershipDecision {
    GamepadOwnershipMode mode = GamepadOwnershipMode::DesktopShellIdle;
    bool pauseRemoteGamepad = false;
    bool enableGamepadUiNav = false;
    bool enableVirtualMouse = false;
    bool enablePlayChords = false;

    bool operator==(const GamepadOwnershipDecision&) const = default;
};

// Total pure decision enforcing strict mutual-exclusion invariants across all 2^7 = 128 states:
//   1. !(enableGamepadUiNav && !pauseRemoteGamepad)
//   2. !(enableVirtualMouse && !pauseRemoteGamepad)
//   3. !(!handheldMode && enableGamepadUiNav)          [D-113 Desktop Tier-1 purity]
//   4. !(!mainWindowFocused && !playSurfaceOpen && enableGamepadUiNav)
constexpr GamepadOwnershipDecision
resolveGamepadOwnership(const GamepadOwnershipInputs& in) noexcept {
    if (in.playSurfaceOpen) {
        if (in.playChromeInteractive) {
            return GamepadOwnershipDecision{
                .mode = GamepadOwnershipMode::RemotePausedForOverlay,
                .pauseRemoteGamepad = true,
                .enableGamepadUiNav = in.handheldMode,
                .enableVirtualMouse = false,
                .enablePlayChords = true,
            };
        }
        if (in.playDesktopInputMode) {
            return GamepadOwnershipDecision{
                .mode = GamepadOwnershipMode::RemotePausedForDesktopMouse,
                .pauseRemoteGamepad = true,
                .enableGamepadUiNav = false,
                .enableVirtualMouse = true,
                .enablePlayChords = true,
            };
        }
        return GamepadOwnershipDecision{
            .mode = GamepadOwnershipMode::RemoteActive,
            .pauseRemoteGamepad = false,
            .enableGamepadUiNav = false,
            .enableVirtualMouse = false,
            .enablePlayChords = true,
        };
    }

    if (in.onInputDiagnosticsOrRemap) {
        return GamepadOwnershipDecision{
            .mode = GamepadOwnershipMode::DiagnosticsPassThrough,
            .pauseRemoteGamepad = false,
            .enableGamepadUiNav = false,
            .enableVirtualMouse = false,
            .enablePlayChords = false,
        };
    }

    if (in.handheldMode && in.mainWindowFocused && !in.hasLiveSatelliteBinding) {
        return GamepadOwnershipDecision{
            .mode = GamepadOwnershipMode::HandheldShellUi,
            .pauseRemoteGamepad = true,
            .enableGamepadUiNav = true,
            .enableVirtualMouse = false,
            .enablePlayChords = false,
        };
    }

    return GamepadOwnershipDecision{
        .mode = in.hasLiveSatelliteBinding ? GamepadOwnershipMode::RemoteActive
                                           : GamepadOwnershipMode::DesktopShellIdle,
        .pauseRemoteGamepad = false,
        .enableGamepadUiNav = false,
        .enableVirtualMouse = false,
        .enablePlayChords = false,
    };
}

} // namespace dish::reducer
