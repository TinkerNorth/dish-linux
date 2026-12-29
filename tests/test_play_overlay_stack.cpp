// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/PlayOverlayStack.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("PlayOverlayStack: strict Z-order unwind & opener focus restoration",
          "[reducer][play-overlay]") {
    PlayOverlayStackState st{};
    CHECK_FALSE(st.isChromeInteractive());
    CHECK_FALSE(st.commandOverlayOpen());

    // 1. Escape on Layer-0 fullscreen exits fullscreen without summoning overlay.
    const auto fsEsc = handlePlayBack(st, PlayBackSource::Escape, /*isFullScreen=*/true);
    CHECK(fsEsc.effect == PlayBackEffect::ExitFullScreen);
    CHECK_FALSE(fsEsc.next.isChromeInteractive());

    // 2. Escape on Layer-0 windowed summons CommandOverlay.
    const auto winEsc = handlePlayBack(st, PlayBackSource::Escape, /*isFullScreen=*/false);
    CHECK(winEsc.effect == PlayBackEffect::SummonOverlay);
    st = winEsc.next;
    CHECK(st.commandOverlayOpen());
    CHECK(st.commandOverlayInteractive());
    CHECK_FALSE(st.autoHideOverlayPaused());

    // 3. Open VideoStream sub-drawer from VideoBtn: overlay hides underneath, auto-hide pauses.
    st = openPlaySubDrawer(st, PlaySubDrawerKind::VideoStream, OverlayControlToken::VideoBtn);
    CHECK(st.isChromeInteractive());
    CHECK_FALSE(st.commandOverlayOpen());
    CHECK(st.activeSubDrawer() == PlaySubDrawerKind::VideoStream);
    CHECK(st.autoHideOverlayPaused());

    // 4. Switching directly to AudioStream replaces VideoStream without stacking two drawers!
    st = openPlaySubDrawer(st, PlaySubDrawerKind::AudioStream, OverlayControlToken::SoundBtn);
    CHECK(st.activeSubDrawer() == PlaySubDrawerKind::AudioStream);
    CHECK(st.depth == 2U);

    // 5. Gamepad B unwinds AudioStream back to CommandOverlay and restores focus to SoundBtn!
    const auto back1 = handlePlayBack(st, PlayBackSource::GamepadB, true);
    CHECK(back1.effect == PlayBackEffect::PoppedToOverlay);
    st = back1.next;
    CHECK(st.commandOverlayOpen());
    CHECK(st.activeSubDrawer() == PlaySubDrawerKind::None);
    CHECK(st.pendingOverlayFocus == OverlayControlToken::SoundBtn);

    // 6. Open ConfirmDialog over CommandOverlay -> Gamepad B closes confirm, keeping overlay open.
    st = openPlayConfirm(st, PlayConfirmKind::CloseApp, OverlayControlToken::CloseAppBtn);
    CHECK(st.activeConfirm() == PlayConfirmKind::CloseApp);
    CHECK(st.commandOverlayOpen());
    CHECK_FALSE(st.commandOverlayInteractive());

    const auto back2 = handlePlayBack(st, PlayBackSource::GamepadB, true);
    CHECK(back2.effect == PlayBackEffect::PoppedToOverlay);
    st = back2.next;
    CHECK(st.activeConfirm() == PlayConfirmKind::None);
    CHECK(st.commandOverlayInteractive());
    CHECK(st.pendingOverlayFocus == OverlayControlToken::CloseAppBtn);

    // 7. Second Gamepad B unwinds CommandOverlay back to clean Layer-0 video and focuses root!
    const auto back3 = handlePlayBack(st, PlayBackSource::GamepadB, true);
    CHECK(back3.effect == PlayBackEffect::PoppedToVideo);
    CHECK_FALSE(back3.next.isChromeInteractive());
    CHECK(back3.next.focusRootVideo);
}

TEST_CASE("PlayOverlayStack: atomic chord toggle & pointer-lock picture click immunity",
          "[reducer][play-overlay]") {
    PlayOverlayStackState st = summonPlayOverlay({});
    st = openPlaySubDrawer(st, PlaySubDrawerKind::Roster, OverlayControlToken::RosterBtn);
    REQUIRE(st.depth == 2U);

    // Atomic chord dismisses ALL layers cleanly instead of stacking overlay behind drawer!
    const PlayOverlayStackState closed = togglePlayChromeChord(st);
    CHECK_FALSE(closed.isChromeInteractive());
    CHECK(closed.depth == 0U);
    CHECK(closed.focusRootVideo);

    // Second chord summons clean CommandOverlay.
    const PlayOverlayStackState reopened = togglePlayChromeChord(closed);
    CHECK(reopened.commandOverlayOpen());
    CHECK(reopened.depth == 1U);

    // DESK-EDGE-21: picture click while pointer-locked is ALWAYS a NoOp.
    const auto lockedClick = handlePlayPictureClick(st, /*pointerLocked=*/true);
    CHECK(lockedClick.effect == PlayBackEffect::NoOp);
    CHECK(lockedClick.next == st);

    // Unlocked picture click pops ONLY the top sub-drawer back to CommandOverlay.
    const auto unlockedClick = handlePlayPictureClick(st, /*pointerLocked=*/false);
    CHECK(unlockedClick.effect == PlayBackEffect::PoppedToOverlay);
    CHECK(unlockedClick.next.commandOverlayInteractive());
}
