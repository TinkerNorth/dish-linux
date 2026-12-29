// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenSessionRegistry.h"
#include "core/screen/ScreenTransientClock.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("ScreenSessionRegistry enforces grant revocation, epoch ordering, and transient clock",
          "[composer][screen][registry]") {
    FakeClock clock(10'000);
    FakeScreenControlTransport transport;
    transport.pcs = {
        {QStringLiteral("pc-1"), QStringLiteral("Living Room"), QStringLiteral("10.0.0.5"), true,
         true, true, true, true},
    };
    dish::arch::Observable<ActivePlayTarget> activeTarget{ActivePlayTarget{}};
    ScreenSessionRegistry reg(&transport, &clock, nullptr, &activeTarget);

    int revokeCount = 0;
    int adminStoppedCount = 0;
    dish::screen::SoundEndNotice lastSoundNotice = dish::screen::SoundEndNotice::None;
    QObject::connect(&reg, &ScreenSessionRegistry::screenGrantRevoked,
                     [&](const QString&) { ++revokeCount; });
    QObject::connect(&reg, &ScreenSessionRegistry::adminStoppedStream,
                     [&](const QString&, const QString&) { ++adminStoppedCount; });
    QObject::connect(&reg, &ScreenSessionRegistry::soundEndedNotice,
                     [&](dish::screen::SoundEndNotice n) { lastSoundNotice = n; });

    // 1. Non-grant 403 MUST NOT revoke screen grant (MS-4).
    dish::models::ScreenResponse forbiddenOther;
    forbiddenOther.httpStatus = 403;
    forbiddenOther.reachable = true;
    forbiddenOther.code = QStringLiteral("ROLE_FORBIDDEN");
    reg.applyScreenResponse(QStringLiteral("pc-1"), forbiddenOther, false, QString(), false);
    CHECK(revokeCount == 0);

    // 2. Explicit 403 SCREEN_NOT_GRANTED revokes grant.
    dish::models::ScreenResponse grantDenied;
    grantDenied.httpStatus = 403;
    grantDenied.reachable = true;
    grantDenied.code = QStringLiteral("SCREEN_NOT_GRANTED");
    reg.applyScreenResponse(QStringLiteral("pc-1"), grantDenied, false, QString(), false);
    CHECK(revokeCount == 1);
    REQUIRE(reg.find(QStringLiteral("pc-1")) != nullptr);
    CHECK(reg.find(QStringLiteral("pc-1"))->grantWithdrawn);

    // 3. Monotonic epoch check + sound ending deferral while main window hidden.
    reg.setMainWindowVisible(false);
    dish::models::ScreenResponse r5;
    r5.httpStatus = 200;
    r5.reachable = true;
    dish::models::ScreenStateDto s5;
    s5.epoch = 5U;
    dish::models::EndedViewingDto soundEnd;
    soundEnd.reason = QStringLiteral("hostMuted");
    soundEnd.what = QStringLiteral("sound");
    soundEnd.epoch = 9U;
    s5.ended = soundEnd;
    r5.state = s5;
    reg.applyScreenResponse(QStringLiteral("pc-1"), r5, false, QString(), false);
    CHECK(transport.clientEpochById.value(QStringLiteral("pc-1")) == 5U);
    CHECK(lastSoundNotice == dish::screen::SoundEndNotice::None); // deferred while hidden

    // Stale epoch 4 is ignored.
    dish::models::ScreenResponse r4 = r5;
    r4.state->epoch = 4U;
    dish::models::EndedViewingDto adminEnd;
    adminEnd.reason = QStringLiteral("adminStopped");
    adminEnd.what = QStringLiteral("picture");
    adminEnd.epoch = 10U;
    r4.state->ended = adminEnd;
    reg.applyScreenResponse(QStringLiteral("pc-1"), r4, false, QString(), false);
    CHECK(adminStoppedCount == 0);

    // Showing window within 10m delivers deferred sound ending notice.
    clock.advanceMs(5'000);
    reg.setMainWindowVisible(true);
    CHECK(lastSoundNotice != dish::screen::SoundEndNotice::None);

    // 4. Deterministic close-app timeout promotes stillRunning banner when active.
    auto& rec = reg.ensure(QStringLiteral("pc-1"));
    rec.closingAppId = QStringLiteral("steam-1");
    rec.closingStartedMs = clock.nowMs();
    dish::models::ScreenAppDto hades;
    hades.id = QStringLiteral("steam-1");
    hades.kind = QStringLiteral("game");
    hades.name = QStringLiteral("Hades");
    hades.running = true;
    rec.lastState.apps.push_back(hades);
    CHECK_FALSE(reg.tickTransientTimeouts(QStringLiteral("pc-1")));
    clock.advanceMs(dish::screen::kCloseAppStillRunningTimeoutMs);
    CHECK(reg.tickTransientTimeouts(QStringLiteral("pc-1")));
    CHECK_FALSE(rec.closingAppId.has_value());
    CHECK(rec.stillRunningAppId == std::optional<QString>(QStringLiteral("steam-1")));
    CHECK(rec.stillRunningAppName == QStringLiteral("Hades"));
}

TEST_CASE("ScreenSessionRegistry suppresses in-flight reply after destruction (H2)",
          "[composer][screen][registry][lifecycle]") {
    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    auto reg = std::make_unique<ScreenSessionRegistry>(&transport, &clock);

    reg->fetchScreenState(QStringLiteral("pc-1"), QStringLiteral("en"));
    REQUIRE(transport.screenFetches.size() == 1U);

    // Destroy registry before reply arrives; delivering must safely no-op.
    reg.reset();
    dish::models::ScreenResponse resp;
    resp.httpStatus = 200;
    resp.reachable = true;
    resp.state = dish::models::ScreenStateDto{};
    CHECK_FALSE(FakeScreenControlTransport::deliverGuarded(transport.screenFetches[0], resp));
}
