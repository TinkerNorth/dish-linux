// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/GamepadOwnershipReducer.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("GamepadOwnershipReducer: exhaustive 128-state truth-table mutual-exclusion proof",
          "[reducer][input][d113]") {
    for (int mask = 0; mask < 128; ++mask) {
        GamepadOwnershipInputs in;
        in.handheldMode = (mask & 0x01) != 0;
        in.mainWindowFocused = (mask & 0x02) != 0;
        in.playSurfaceOpen = (mask & 0x04) != 0;
        in.playChromeInteractive = (mask & 0x08) != 0;
        in.playDesktopInputMode = (mask & 0x10) != 0;
        in.hasLiveSatelliteBinding = (mask & 0x20) != 0;
        in.onInputDiagnosticsOrRemap = (mask & 0x40) != 0;

        const GamepadOwnershipDecision dec = resolveGamepadOwnership(in);

        // Invariant 1: Gamepad UI nav NEVER runs concurrently with active remote gamepad output!
        CHECK_FALSE((dec.enableGamepadUiNav && !dec.pauseRemoteGamepad));

        // Invariant 2: Virtual Mouse NEVER runs concurrently with active remote gamepad output!
        CHECK_FALSE((dec.enableVirtualMouse && !dec.pauseRemoteGamepad));

        // Invariant 3 (LH-XPLAT-02 Desktop Tier-1 purity): Desktop Linux NEVER enables UI nav!
        CHECK_FALSE((!in.handheldMode && dec.enableGamepadUiNav));

        // Invariant 4: Unfocused shell with no Play surface NEVER enables UI nav!
        CHECK_FALSE((!in.mainWindowFocused && !in.playSurfaceOpen && dec.enableGamepadUiNav));
    }

    // Key concrete scenarios:
    // A. Handheld focused AppShell with no live binding -> HandheldShellUi.
    const auto deckIdle = resolveGamepadOwnership(GamepadOwnershipInputs{
        .handheldMode = true,
        .mainWindowFocused = true,
    });
    CHECK(deckIdle.mode == GamepadOwnershipMode::HandheldShellUi);
    CHECK(deckIdle.enableGamepadUiNav);
    CHECK(deckIdle.pauseRemoteGamepad);

    // B. Desktop Play overlay open -> pauses remote gamepad WITHOUT enabling shell UI nav.
    const auto desktopOverlay = resolveGamepadOwnership(GamepadOwnershipInputs{
        .handheldMode = false,
        .playSurfaceOpen = true,
        .playChromeInteractive = true,
    });
    CHECK(desktopOverlay.mode == GamepadOwnershipMode::RemotePausedForOverlay);
    CHECK(desktopOverlay.pauseRemoteGamepad);
    CHECK_FALSE(desktopOverlay.enableGamepadUiNav);
    CHECK(desktopOverlay.enablePlayChords);

    // C. Handheld Play Game Mode -> unobstructed remote gamepad + Play chords only.
    const auto deckGame = resolveGamepadOwnership(GamepadOwnershipInputs{
        .handheldMode = true,
        .playSurfaceOpen = true,
    });
    CHECK(deckGame.mode == GamepadOwnershipMode::RemoteActive);
    CHECK_FALSE(deckGame.pauseRemoteGamepad);
    CHECK_FALSE(deckGame.enableGamepadUiNav);
    CHECK(deckGame.enablePlayChords);
}
