// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/ScreenRestartBackoff.h"
#include "core/reducer/ScreenSessionReducer.h"
#include "core/screen/ScreenTransientClock.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::screen;
using namespace dish::reducer;

TEST_CASE("ScreenTransientClock expires banners, close timeout, and 10m local ending cleanly",
          "[screen][core][clock]") {
    ScreenTransientTimers timers{};
    timers.closingActive = true;
    timers.closingStartedMs = 1'000;
    timers.stillRunningUntilMs = 2'500;
    timers.soundFailedUntilMs = 3'000;
    timers.soundOffUntilMs = 3'500;
    timers.localPictureEnd = PlayEndKind::ConnectionLost;
    timers.localEndingSinceMs = 1'000;

    CHECK(isTransientActive(timers.stillRunningUntilMs, 2'499));
    CHECK_FALSE(isTransientActive(timers.stillRunningUntilMs, 2'500));

    const auto early = evaluateScreenTransientTimers(timers, 2'000);
    CHECK_FALSE(early.anyChanged());

    const auto mid = evaluateScreenTransientTimers(timers, 3'500);
    CHECK(mid.stillRunningExpired);
    CHECK(mid.soundFailedExpired);
    CHECK(mid.soundOffExpired);
    CHECK_FALSE(mid.closingTimedOut);
    CHECK_FALSE(mid.localEndingExpired);

    const auto closeExpired =
        evaluateScreenTransientTimers(timers, 1'000 + kCloseAppStillRunningTimeoutMs);
    CHECK(closeExpired.closingTimedOut);
    CHECK_FALSE(closeExpired.localEndingExpired);

    const auto endingExpired = evaluateScreenTransientTimers(timers, 1'000 + kLocalEndingExpiryMs);
    CHECK(endingExpired.localEndingExpired);
}

TEST_CASE("ScreenRestartBackoff doubles up to cap and resets cleanly", "[screen][core][backoff]") {
    ScreenRestartBackoff backoff;
    CHECK(backoff.nextDelayMs() == 250);
    CHECK(backoff.nextDelayMs() == 500);
    CHECK(backoff.nextDelayMs() == 1'000);
    CHECK(backoff.nextDelayMs() == 2'000);
    CHECK(backoff.nextDelayMs() == 2'000);
    CHECK(backoff.nextDelayMs() == 2'000);

    backoff.reset();
    CHECK(backoff.attempts() == 0U);
    CHECK(backoff.nextDelayMs() == 250);
}

TEST_CASE("ScreenSessionReducer selects Protocol v8 join and takeover display targets",
          "[screen][core][multistream]") {
    const std::vector<JoinStreamCandidate> streams = {{"s-1", "disp-stream"}};
    const std::vector<JoinSessionCandidate> sessions = {
        {"disp-own", true, true},
        {"disp-join", true, false},
    };
    const std::vector<JoinDisplayCandidate> displays = {
        {"disp-prim", 0, true},
        {"disp-busy", 2, false},
    };

    // Tier 1: explicit streamId
    CHECK(selectJoinTargetDisplayId("s-1", streams, sessions, displays) == "disp-stream");
    // Tier 2: explicit session/display id
    CHECK(selectJoinTargetDisplayId("disp-busy", streams, sessions, displays) == "disp-busy");
    // Tier 3: first joinable non-own session
    CHECK(selectJoinTargetDisplayId("", streams, sessions, displays) == "disp-join");
    // Tier 4: first display with attachCount > 0
    CHECK(selectJoinTargetDisplayId("", {}, {}, displays) == "disp-busy");
    // Tier 5: primary display fallback
    CHECK(selectJoinTargetDisplayId("", {}, {}, {{"disp-prim", 0, true}}) == "disp-prim");

    CHECK(selectTakeOverTargetDisplayId("s-1", streams, sessions) == "disp-stream");
    CHECK(selectTakeOverTargetDisplayId("", streams, sessions) == "disp-join");
}

TEST_CASE("ScreenSessionReducer normalizes v8 and legacy audio routes", "[screen][core][audio]") {
    CHECK(normalizeAudioRouteV8("picture") == "with_stream");
    CHECK(normalizeAudioRouteV8("self") == "device_only");
    CHECK(normalizeAudioRouteV8("none") == "off");
    CHECK(normalizeAudioRouteV8("both") == "both");
    CHECK(isValidAudioRouteV8("pc_only"));
    CHECK_FALSE(isValidAudioRouteV8("unknown"));

    CHECK(legacyAudioRouteForV8("with_stream", "") == "picture");
    CHECK(legacyAudioRouteForV8("both", "") == "picture");
    CHECK(legacyAudioRouteForV8("device_only", "") == "self");
    CHECK(legacyAudioRouteForV8("pc_only", "") == "none");
    CHECK(legacyAudioRouteForV8("off", "") == "none");
}
