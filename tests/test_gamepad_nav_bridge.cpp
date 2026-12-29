// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/HandheldEnvironment.h"
#include "source/input/GamepadNavBridge.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::source::nav;

TEST_CASE("GamepadNavBridge: uiNavActive defaults false (Desktop Tier-1 purity) & isolates "
          "per-pad chord state",
          "[input][gamepad-nav][d113]") {
    GamepadNavBridge nav;
    CHECK_FALSE(nav.uiNavigationActive());

    int confirms = 0;
    int overlays = 0;
    QObject::connect(&nav, &GamepadNavBridge::confirmPressed, [&] { ++confirms; });
    QObject::connect(&nav, &GamepadNavBridge::playOverlayChordTriggered, [&] { ++overlays; });

    // Default Desktop state: buttons pass straight through untouched!
    CHECK_FALSE(nav.processGamepadStateForPad(0U, 0x1000U, 0, 0, 0U, 1000));
    nav.drainPendingEvents();
    CHECK(confirms == 0);

    // Enable Handheld UI nav -> pad 0 A-press consumes and emits confirm; pad 1 independent!
    nav.setUiNavigationActive(true);
    CHECK(nav.processGamepadStateForPad(0U, 0x1000U, 0, 0, 0U, 1100));
    CHECK(nav.processGamepadStateForPad(1U, 0x1000U, 0, 0, 0U, 1100));
    nav.drainPendingEvents();
    CHECK(confirms >= 1);

    // During unobstructed Game Mode Play: normal buttons pass through, while 4-button chord
    // (LB+RB+Select+Start = 0x0330) fires cleanly without cross-pad clobbering.
    nav.setUiNavigationActive(false);
    nav.setPlaySurfaceActive(true);
    nav.setPlayChromeInteractive(false);
    CHECK_FALSE(nav.processGamepadStateForPad(2U, 0x1000U, 0, 0, 0U, 1200));
    CHECK(nav.processGamepadStateForPad(2U, 0x0330U, 0, 0, 0U, 1210));
    // Pad 3 still sees clean edge even while Pad 2 holds the chord!
    CHECK_FALSE(nav.processGamepadStateForPad(3U, 0x0000U, 0, 0, 0U, 1220));
    nav.drainPendingEvents();
    CHECK(overlays == 1);
}

TEST_CASE("HandheldEnvironment: autoHandheld requires cliHandheldFlag or Gamescope (never laptop "
          "<= 900 px)",
          "[reducer][handheld][regression]") {
    using namespace dish::reducer;

    // 1366x768 laptop with STEAM_DECK=1 and built-in pad outside Gamescope MUST stay Desktop!
    HandheldSignals laptop{};
    laptop.steamDeckEnv = true;
    laptop.compactPrimaryDisplay = true;
    laptop.builtInHandheldPad = true;
    const auto laptopVerdict = evaluateHandheldMode(UiLayoutPreference::Auto, laptop);
    CHECK_FALSE(laptopVerdict.handheldMode);
    CHECK_FALSE(laptopVerdict.singleWindowPlay);

    // Inside Gamescope Wayland -> auto-enables Handheld & single-window Play.
    HandheldSignals deckWayland{};
    deckWayland.gamescopeWayland = true;
    const auto deckVerdict = evaluateHandheldMode(UiLayoutPreference::Auto, deckWayland);
    CHECK(deckVerdict.insideGamescope);
    CHECK(deckVerdict.handheldMode);
    CHECK(deckVerdict.singleWindowPlay);

    // Inside Gamescope Desktop session -> auto-enables Handheld & single-window Play.
    HandheldSignals deckDesktop{};
    deckDesktop.gamescopeDesktop = true;
    CHECK(evaluateHandheldMode(UiLayoutPreference::Auto, deckDesktop).handheldMode);

    // Explicit --handheld CLI flag -> enables Handheld.
    HandheldSignals cli{};
    cli.cliHandheldFlag = true;
    CHECK(evaluateHandheldMode(UiLayoutPreference::Auto, cli).handheldMode);
}
