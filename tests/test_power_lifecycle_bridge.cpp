// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PowerLifecycleBridge.h"
#include "core/screen/ScreenTransientClock.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("PowerLifecycleBridge putPcToSleep maps outcomes and stops local playback",
          "[composer][power]") {
    FakeClock clock(10'000);
    FakeScreenControlTransport transport;
    transport.pcs = {{QStringLiteral("pc-1"), QStringLiteral("Desk"), QStringLiteral("10.0.0.2"),
                      true, true, true, true, true}};

    int stopCalls = 0;
    PowerLifecycleBridge::Callbacks cbs;
    cbs.activePlayback = [] {
        PowerLifecycleBridge::ActivePlaybackSnapshot snap;
        snap.isSatellite = true;
        snap.hasVideo = true;
        snap.speaksV8 = true;
        snap.connectionId = QStringLiteral("pc-1");
        snap.activeMultiStreamId = QStringLiteral("ms-42");
        return snap;
    };
    cbs.stopLocalPlayback = [&](bool) { ++stopCalls; };

    PowerLifecycleBridge bridge(&transport, nullptr, cbs, &clock);
    std::vector<HostSleepOutcome> outcomes;
    QObject::connect(&bridge, &PowerLifecycleBridge::hostSleepCompleted,
                     [&](const QString&, HostSleepOutcome o) { outcomes.push_back(o); });

    REQUIRE(bridge.putPcToSleep(QStringLiteral("pc-1")));
    CHECK(stopCalls == 1);
    REQUIRE(transport.acks.size() == 1U);
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.acks[0], 200, true, QString()));

    REQUIRE(bridge.putPcToSleep(QStringLiteral("pc-1")));
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.acks[1], 403, true, QString()));

    REQUIRE(bridge.putPcToSleep(QStringLiteral("pc-1")));
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.acks[2], 500, false, QString()));

    REQUIRE(outcomes.size() == 3U);
    CHECK(outcomes[0] == HostSleepOutcome::Succeeded);
    CHECK(outcomes[1] == HostSleepOutcome::ForbiddenOnHost);
    CHECK(outcomes[2] == HostSleepOutcome::Failed);
}

TEST_CASE("PowerLifecycleBridge shutdown is strictly idempotent (H6) and leaves v8 cleanly",
          "[composer][power][lifecycle]") {
    FakeClock clock(5'000);
    FakeScreenControlTransport transport;

    PowerLifecycleBridge::Callbacks cbs;
    cbs.activePlayback = [] {
        PowerLifecycleBridge::ActivePlaybackSnapshot snap;
        snap.isSatellite = true;
        snap.hasVideo = true;
        snap.speaksV8 = true;
        snap.connectionId = QStringLiteral("pc-1");
        snap.activeMultiStreamId = QStringLiteral("ms-99");
        return snap;
    };

    PowerLifecycleBridge bridge(&transport, nullptr, cbs, &clock);
    int doneCount = 0;
    CHECK(bridge.shutdown([&] { ++doneCount; }));
    REQUIRE(transport.streamDeletes.size() == 1U);
    CHECK(transport.streamDeletes[0].streamId == QStringLiteral("ms-99"));
    CHECK_FALSE(transport.streamDeletes[0].stopApp); // MS-LIN-05: never kill shared game

    // Second shutdown call is a safe no-op that still invokes onDispatchedDone immediately.
    CHECK_FALSE(bridge.shutdown([&] { ++doneCount; }));
    CHECK(transport.streamDeletes.size() == 1U);
    CHECK(doneCount == 1);

    // Completing the first DELETE invokes the first callback.
    transport.streamDeletes[0].cb(200, true, QString());
    CHECK(doneCount == 2);
}

TEST_CASE("PowerLifecycleBridge sleep-resume expires deterministically on FakeClock",
          "[composer][power][clock]") {
    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    transport.pcs = {{QStringLiteral("pc-1"), QStringLiteral("Desk"), QStringLiteral("10.0.0.2"),
                      false, true, true, true, true}};

    QString resumedConn;
    QString resumedApp;
    PowerLifecycleBridge::Callbacks cbs;
    cbs.activePlayback = [] {
        PowerLifecycleBridge::ActivePlaybackSnapshot snap;
        snap.isSatellite = true;
        snap.hasVideo = true;
        snap.connectionId = QStringLiteral("pc-1");
        snap.appId = QStringLiteral("game-7");
        return snap;
    };
    cbs.playSatelliteApp = [&](const QString& c, const QString& a) {
        resumedConn = c;
        resumedApp = a;
    };

    PowerLifecycleBridge bridge(&transport, nullptr, cbs, &clock);
    bridge.prepareForSleep();
    bridge.resumeFromSleep();
    CHECK(bridge.isReconnectingFromSleep());
    CHECK(bridge.sleepResumeConnId() == QStringLiteral("pc-1"));

    clock.advanceMs(11'999);
    CHECK_FALSE(bridge.tickTimeouts());
    CHECK(bridge.isReconnectingFromSleep());

    clock.advanceMs(1);
    CHECK(bridge.tickTimeouts());
    CHECK_FALSE(bridge.isReconnectingFromSleep());

    // Live reconnection before expiry resumes the saved app.
    bridge.prepareForSleep();
    bridge.resumeFromSleep();
    CHECK(bridge.onPcBecameLive(QStringLiteral("pc-1")));
    CHECK(resumedConn == QStringLiteral("pc-1"));
    CHECK(resumedApp == QStringLiteral("game-7"));
}

TEST_CASE("PowerLifecycleBridge suppresses putHostToSleep callback after destruction (H2)",
          "[composer][power][lifecycle]") {
    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    auto bridge = std::make_unique<PowerLifecycleBridge>(&transport, nullptr,
                                                         PowerLifecycleBridge::Callbacks{}, &clock);
    REQUIRE(bridge->putPcToSleep(QStringLiteral("pc-1")));
    REQUIRE(transport.acks.size() == 1U);
    bridge.reset();
    CHECK_FALSE(
        FakeScreenControlTransport::deliverGuarded(transport.acks[0], 200, true, QString()));
}

TEST_CASE("X-14 PowerLifecycleBridge Wake-on-LAN waits 90 s and can be cancelled cleanly",
          "[composer][power][clock][x14]") {
    CHECK(dish::screen::kWakeOnLanTimeoutMs == 90'000LL);

    FakeClock clock(10'000);
    FakeScreenControlTransport transport;
    transport.pcs = {{QStringLiteral("pc-1"), QStringLiteral("Desk"), QStringLiteral("10.0.0.2"),
                      false, true, true, true, true}};
    transport.macById.insert(QStringLiteral("pc-1"), QStringLiteral("AA:BB:CC:DD:EE:FF"));

    int wolSent = 0;
    QString playedConn;
    QString playedApp;
    PowerLifecycleBridge::Callbacks cbs;
    cbs.sendWakeOnLan = [&](const QString&, const QString&) {
        ++wolSent;
        return true;
    };
    cbs.playSatelliteApp = [&](const QString& c, const QString& a) {
        playedConn = c;
        playedApp = a;
    };

    PowerLifecycleBridge bridge(&transport, nullptr, cbs, &clock);
    int stateSignals = 0;
    QObject::connect(&bridge, &PowerLifecycleBridge::stateChanged, [&] { ++stateSignals; });

    SECTION("remains waking past 35 s and expires cleanly at 90 s") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-42")));
        CHECK(wolSent == 1);
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(stateSignals == 1);

        // Well past the old 35 s timeout: still waiting for a slow-booting PC.
        clock.advanceMs(60'000);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));

        clock.advanceMs(29'999);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));

        clock.advanceMs(1);
        CHECK(bridge.tickTimeouts());
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));

        // Coming live after expiry must not launch the stale queued app.
        CHECK_FALSE(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK(playedApp.isEmpty());
    }

    SECTION("PC coming live at 60 s launches queued game") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-42")));
        clock.advanceMs(60'000);
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(playedConn == QStringLiteral("pc-1"));
        CHECK(playedApp == QStringLiteral("game-42"));
    }

    SECTION("cancelling Wake-on-LAN stops waiting and drops queued game launch") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-42")));
        REQUIRE(bridge.isWakingPc(QStringLiteral("pc-1")));
        const int beforeCancel = stateSignals;

        CHECK(bridge.cancelWakePc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(stateSignals == beforeCancel + 1);
        // Second cancel is an idempotent no-op.
        CHECK_FALSE(bridge.cancelWakePc(QStringLiteral("pc-1")));

        // If the PC finishes booting later, the cancelled launch must not fire.
        CHECK_FALSE(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK(playedApp.isEmpty());
    }
}
