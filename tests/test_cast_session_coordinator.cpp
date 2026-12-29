// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CastSessionCoordinator.h"
#include "composer/ScreenSessionRegistry.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("CastSessionCoordinator deduplicates target scans, normalizes overlay, and reads TV name",
          "[composer][screen][cast]") {
    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    ScreenSessionRegistry reg(&transport, &clock);
    CastSessionCoordinator cast(&transport, &reg);

    CHECK(cast.castOverlayModeFor(QStringLiteral("pc-1")) == QStringLiteral("intro"));
    cast.setCastOverlay(QStringLiteral("pc-1"), QStringLiteral("always"));
    CHECK(cast.castOverlayModeFor(QStringLiteral("pc-1")) == QStringLiteral("pinned"));
    REQUIRE(transport.acks.size() == 1U);
    CHECK(transport.acks[0].kind == QStringLiteral("castOverlay"));
    CHECK(transport.acks[0].detail == QStringLiteral("pinned"));

    // Duplicate refreshTargets while in-flight is coalesced.
    cast.refreshTargets(QStringLiteral("pc-1"));
    cast.refreshTargets(QStringLiteral("pc-1"));
    REQUIRE(transport.targetFetches.size() == 1U);
    REQUIRE(reg.find(QStringLiteral("pc-1")) != nullptr);
    CHECK(reg.find(QStringLiteral("pc-1"))->scanningTargets);

    dish::models::CastTargetsResponse resp;
    resp.httpStatus = 200;
    resp.reachable = true;
    dish::models::CastTargetsDto dto;
    dto.searching = false;
    dish::models::CastTargetDto tv;
    tv.id = QStringLiteral("tv-1");
    tv.name = QStringLiteral("Living Room TV");
    dto.targets.push_back(tv);
    resp.data = dto;
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.targetFetches[0], resp));
    CHECK_FALSE(reg.find(QStringLiteral("pc-1"))->scanningTargets);
    CHECK(reg.find(QStringLiteral("pc-1"))->hasCastTargets);

    cast.recordRequestedCastTarget(QStringLiteral("pc-1"), QStringLiteral("tv-1"));
    CHECK(reg.find(QStringLiteral("pc-1"))->lastRequestedCastTargetName ==
          QStringLiteral("Living Room TV"));

    // Verify TV projection from ScreenStateDto.
    auto& rec = reg.ensure(QStringLiteral("pc-1"));
    rec.hasScreenState = true;
    rec.lastState.video.on = QStringLiteral("cast");
    rec.lastState.video.name = QStringLiteral("Living Room TV");
    rec.lastState.video.sentBy = QStringLiteral("self");
    CHECK(cast.castTvNameFor(QStringLiteral("pc-1")) == QStringLiteral("Living Room TV"));
    CHECK(cast.castSentBySelfFor(QStringLiteral("pc-1")));
}

TEST_CASE("CastSessionCoordinator suppresses in-flight target reply after destruction (H2)",
          "[composer][screen][cast][lifecycle]") {
    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    ScreenSessionRegistry reg(&transport, &clock);
    auto cast = std::make_unique<CastSessionCoordinator>(&transport, &reg);

    cast->refreshTargets(QStringLiteral("pc-1"));
    REQUIRE(transport.targetFetches.size() == 1U);
    cast.reset();

    dish::models::CastTargetsResponse resp;
    resp.httpStatus = 200;
    resp.reachable = true;
    CHECK_FALSE(FakeScreenControlTransport::deliverGuarded(transport.targetFetches[0], resp));
}
