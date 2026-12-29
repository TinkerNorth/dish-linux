// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/MultiStreamSessionReducer.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("MultiStreamSessionReducer: least-privilege callerRole & snake_case reasons",
          "[reducer][multistream]") {
    CHECK(parseCallerRole("") == CallerRole::Guest);
    CHECK(parseCallerRole("unknown") == CallerRole::Guest);
    CHECK(parseCallerRole("guest") == CallerRole::Guest);
    CHECK(parseCallerRole("admin") == CallerRole::Admin);
    CHECK(callerRoleWireToken(CallerRole::Admin) == "admin");
    CHECK(callerRoleWireToken(CallerRole::Guest) == "guest");

    CHECK(parseSeparateScreenReason("driver_not_installed") ==
          SeparateScreenReason::DriverNotInstalled);
    CHECK(parseSeparateScreenReason("driver_outdated") == SeparateScreenReason::DriverOutdated);
    CHECK(parseSeparateScreenReason("driver_unhealthy") == SeparateScreenReason::DriverUnhealthy);
    CHECK(parseSeparateScreenReason("limit_reached") == SeparateScreenReason::LimitReached);
    CHECK(parseSeparateScreenReason("os_unsupported") == SeparateScreenReason::OsUnsupported);
    CHECK(parseSeparateScreenReason("single_display_only") ==
          SeparateScreenReason::SingleDisplayOnly);
    CHECK(separateScreenReasonToken(SeparateScreenReason::DriverNotInstalled) ==
          "driver_not_installed");
    CHECK(separateScreenReasonToken(SeparateScreenReason::SingleDisplayOnly) ==
          "single_display_only");
}

TEST_CASE("MultiStreamSessionReducer: VDD current & newer ready, UPPER_SNAKE error codes",
          "[reducer][multistream]") {
    VirtualDisplayDriverState vdd;
    vdd.installed = true;
    vdd.versionState = parseVirtualDisplayVersionState("current");
    CHECK(isVirtualDisplayDriverReady(vdd));
    vdd.versionState = parseVirtualDisplayVersionState("newer");
    CHECK(isVirtualDisplayDriverReady(vdd));
    vdd.versionState = parseVirtualDisplayVersionState("outdated");
    CHECK_FALSE(isVirtualDisplayDriverReady(vdd));
    vdd.versionState = parseVirtualDisplayVersionState("unhealthy");
    CHECK_FALSE(isVirtualDisplayDriverReady(vdd));

    CHECK(parseMultiStreamErrorCode("SCREEN_NOT_GRANTED", 403) ==
          MultiStreamErrorKind::ScreenNotGranted);
    CHECK(parseMultiStreamErrorCode("TAKEOVER_REQUIRES_ADMIN", 403) ==
          MultiStreamErrorKind::TakeoverRequiresAdmin);
    CHECK(parseMultiStreamErrorCode("VIRTUAL_DISPLAY_DRIVER_OUTDATED", 409) ==
          MultiStreamErrorKind::VirtualDisplayDriverOutdated);
    CHECK(parseMultiStreamErrorCode("SESSION_STARTED_BY_OTHER", 409) ==
          MultiStreamErrorKind::SessionStartedByOther);

    // ONLY SCREEN_NOT_GRANTED revokes screenGranted (ERR-WIRE-08).
    CHECK(shouldRevokeScreenGrant(403, "SCREEN_NOT_GRANTED"));
    CHECK_FALSE(shouldRevokeScreenGrant(403, "TAKEOVER_REQUIRES_ADMIN"));
    CHECK_FALSE(shouldRevokeScreenGrant(403, "FORBIDDEN"));
}

TEST_CASE("MultiStreamSessionReducer: Law MS-1 HTTP 201 grace immunity prevents self-destruction",
          "[reducer][multistream][regression]") {
    ActiveV8Stream own;
    own.streamId = "42";
    own.createdAtMs = 10'000;
    own.hasVideo = true;

    // 1. Inside 4000 ms grace window, even an empty multiStream report keeps own stream alive!
    CHECK(reconcileOwnV8Stream(own, {}, true, 10'500) == ViewerReconcileAction::Keep);
    CHECK(reconcileOwnV8Stream(own, {}, true, 13'999) == ViewerReconcileAction::Keep);

    // 2. When reported in multiStream.streams[], always Keep regardless of elapsed time.
    CHECK(reconcileOwnV8Stream(own, {"42"}, true, 25'000) == ViewerReconcileAction::Keep);

    // 3. When server omitted multiStream block altogether, never tear down.
    CHECK(reconcileOwnV8Stream(own, {}, false, 25'000) == ViewerReconcileAction::Keep);

    // 4. Past grace window with explicit multiStream block omitting stream 42 -> Stop.
    CHECK(reconcileOwnV8Stream(own, {"99"}, true, 14'500) == ViewerReconcileAction::Stop);
}

TEST_CASE("MultiStreamSessionReducer: Law MS-3 privacy-safe Guest other-viewer discovery & D-112 "
          "CTAs",
          "[reducer][multistream]") {
    MultiStreamPcState st;
    st.speaksV8 = true;
    st.screenGranted = true;
    st.callerRole = CallerRole::Guest;
    st.otherActiveVideoStreams = 1U;
    st.activeViewerCount = 2U;
    st.canCreateVirtualDisplay = false;
    st.separateScreenReason = SeparateScreenReason::DriverNotInstalled;
    st.displays.push_back(DisplayInventoryEntry{
        .id = "disp:0",
        .label = "Monitor 1",
        .kind = "physical",
        .primary = true,
        .attachCount = 1,
    });

    CHECK(hasOtherActiveViewer(st));
    CHECK(findPrimaryActiveDisplayId(st) == "disp:0");
    CHECK_FALSE(canStartSeparateScreenFor(st));

    const auto cta = derivePlayCta(st, false);
    CHECK(cta.primary == StreamCtaKind::JoinStream);
    CHECK(cta.secondary == StreamCtaKind::None);
    CHECK_FALSE(cta.allowBareStop);
    CHECK(cta.closeAppConfirmsViewerCount);
    CHECK(cta.viewerCount == 2U);

    // Adding an unused physical display enables StartNewScreen even without VDD!
    st.hasUnusedPhysicalDisplay = true;
    CHECK(canStartSeparateScreenFor(st));
    const auto cta2 = derivePlayCta(st, false);
    CHECK(cta2.secondary == StreamCtaKind::StartNewScreen);

    // Sound-Alone write integrity law (AUD-11).
    CHECK(liveSettingsWriteNeedsVideoField(true));
    CHECK_FALSE(liveSettingsWriteNeedsVideoField(false));
}
