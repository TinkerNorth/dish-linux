// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ApplyBindingCoordinator.h"
#include "fakes/FakeClock.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("ApplyBindingCoordinator sequences path switch, bind readback, cancel rollback, and "
          "fallback deterministically over ManualScheduler",
          "[composer][apply]") {
    FakeClock clock(1'000);
    ManualScheduler scheduler(&clock);

    dish::models::ControllerSlot slot;
    slot.id = QStringLiteral("sdl:1");
    slot.pathSupported = true;
    slot.bluetooth = false;
    slot.desiredPath = dish::reducer::PathChoice::Standard;
    slot.pathPhase = dish::reducer::UsbPhase::Routed;

    QString lastPathSet;
    QString boundHost;
    bool rolledBack = false;
    bool draftWritten = false;

    ApplyBindingCoordinator::Callbacks cbs;
    cbs.resolveSlotIdForBind = [&](const QString& id) {
        return id == slot.id ? slot.id : QString();
    };
    cbs.effectiveSlotId = [&](const QString& id) { return id; };
    cbs.slotById = [&](const QString& id) -> const dish::models::ControllerSlot* {
        return id == slot.id ? &slot : nullptr;
    };
    cbs.isMoonlightHost = [](const QString& connId) { return connId == QLatin1String("ml-1"); };
    cbs.setSlotPath = [&](const QString&, const QString& path) {
        lastPathSet = path;
        slot.desiredPath = path == QLatin1String("direct") ? dish::reducer::PathChoice::Direct
                                                           : dish::reducer::PathChoice::Standard;
        slot.pathPhase = dish::reducer::UsbPhase::Claiming;
    };
    cbs.captureRollbackSnapshot = [](const QString& id, const QString& conn) {
        ApplyBindSnapshot snap;
        snap.active = true;
        snap.slotId = id;
        snap.effSlotId = id;
        snap.targetConnectionId = conn;
        return snap;
    };
    cbs.restoreRollbackSnapshot = [&](const ApplyBindSnapshot&) { rolledBack = true; };
    cbs.writeDraftSettings = [&](const ApplyBindingDraft&, bool) { draftWritten = true; };
    cbs.bindSatellite = [&](const QString&, const QString& conn) {
        boundHost = conn;
        slot.boundConnectionId = conn;
    };

    ApplyBindingCoordinator coord(cbs, &scheduler);
    bool finished = false;
    bool finishedOk = false;
    QString failureToken;
    bool fellBack = false;
    QObject::connect(&coord, &ApplyBindingCoordinator::applyFinished,
                     [&](bool ok, const QString& tok, bool fb) {
                         finished = true;
                         finishedOk = ok;
                         failureToken = tok;
                         fellBack = fb;
                     });

    // 1. Direct path switch -> settles -> satellite bind readback succeeds.
    ApplyBindingDraft draft;
    draft.slotId = QStringLiteral("sdl:1");
    draft.connectionId = QStringLiteral("sat-1");
    draft.desiredPath = QStringLiteral("direct");
    coord.start(draft);
    CHECK(coord.inFlight());
    CHECK(lastPathSet == QStringLiteral("direct"));
    CHECK(coord.state().phase == dish::reducer::ApplyPhase::SwitchingPath);

    // Path settles as Direct on next 250 ms tick.
    slot.pathPhase = dish::reducer::UsbPhase::Direct;
    slot.usbDirect = true;
    slot.liveRates.directPollHz = 250;
    scheduler.advanceAndRun(ApplyBindingCoordinator::kApplyTickMs);
    CHECK(draftWritten);
    CHECK(boundHost == QStringLiteral("sat-1"));
    CHECK(coord.state().phase == dish::reducer::ApplyPhase::Binding);

    // Satellite connects and reports accepted binding on subsequent tick.
    dish::models::ConnectionSummary liveSummary;
    liveSummary.live = dish::models::LinkState::Connected;
    slot.boundStatus = liveSummary;
    slot.bindingResult = 0U;
    scheduler.advanceAndRun(ApplyBindingCoordinator::kApplyTickMs);
    scheduler.advanceAndRun(ApplyBindingCoordinator::kApplyTickMs);
    CHECK(finished);
    CHECK(finishedOk);
    CHECK_FALSE(fellBack);
    CHECK(scheduler.pendingCount() == 0U);

    // 2. Cancel during Binding runs atomic rollback snapshot.
    finished = false;
    rolledBack = false;
    slot.boundStatus.reset();
    slot.boundConnectionId.reset();
    coord.start(draft);
    REQUIRE(coord.state().phase == dish::reducer::ApplyPhase::Binding);
    coord.cancel();
    CHECK(rolledBack);
    CHECK(finished);
    CHECK_FALSE(finishedOk);
    CHECK(failureToken == QStringLiteral("cancelled"));
    CHECK(scheduler.pendingCount() == 0U);

    // 3. Moonlight bind settles immediately without waiting on satellite readback.
    finished = false;
    draft.connectionId = QStringLiteral("ml-1");
    coord.start(draft);
    CHECK(finished);
    CHECK(finishedOk);
    CHECK(scheduler.pendingCount() == 0U);
}
