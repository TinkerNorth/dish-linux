// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "MoonlightFakeHost.h"
#include "QSettingsFixture.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/screen/ScreenTransientClock.h"
#include "core/screen/WakeSessionMachine.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeScreenControlTransport.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionMaps.h"
#include "qml/PlayViewMaps.h"
#include "qml/PlayViewModel.h"
#include "repository/MoonlightHostRepository.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/notification/DishNotifications.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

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

TEST_CASE("X-14 WakeSessionMachine implements D-116 15 s still-waiting, 1 Hz polls, 90 s timeout, "
          "token isolation, and late-answer policy",
          "[core][power][x14]") {
    using dish::screen::WakePhase;
    using dish::screen::WakeSessionMachine;

    CHECK(dish::screen::kWakeOnLanTimeoutMs == 90'000LL);
    CHECK(dish::screen::kWakeStillWaitingAfterMs == 15'000LL);
    CHECK(dish::screen::kWakePollIntervalMs == 1'000LL);

    WakeSessionMachine m;
    CHECK(m.phase() == WakePhase::Idle);
    CHECK_FALSE(m.isWaiting());
    CHECK_FALSE(m.cancel());

    const std::uint64_t tok1 = m.start(10'000, /*isMoonlight=*/false, std::string("game-7"));
    CHECK(tok1 == 1ULL);
    CHECK(m.phase() == WakePhase::Waking);
    CHECK(m.isWaiting());
    CHECK_FALSE(m.isStillWaiting());
    CHECK(m.matchesAttempt(tok1));

    // Sub-second tick: no poll, no phase change.
    auto t = m.tick(10'500);
    CHECK_FALSE(t.shouldPoll);
    CHECK_FALSE(t.phaseChanged);
    CHECK_FALSE(t.timedOutNow);

    // 1 Hz poll tick at +1 s.
    t = m.tick(11'000);
    CHECK(t.shouldPoll);
    CHECK_FALSE(t.phaseChanged);
    CHECK(t.attemptToken == tok1);

    // 14.999 s: still Waking (not yet StillWaiting).
    t = m.tick(24'999);
    CHECK(t.shouldPoll);
    CHECK_FALSE(t.phaseChanged);
    CHECK(m.phase() == WakePhase::Waking);

    // 15.000 s: promotes to StillWaiting ("Still waiting for the PC").
    t = m.tick(25'000);
    CHECK(t.phaseChanged);
    CHECK_FALSE(t.timedOutNow);
    CHECK(m.phase() == WakePhase::StillWaiting);
    CHECK(m.isWaiting());
    CHECK(m.isStillWaiting());

    // 89.999 s: still waiting, not expired.
    t = m.tick(99'999);
    CHECK(t.shouldPoll);
    CHECK_FALSE(t.phaseChanged);
    CHECK_FALSE(t.timedOutNow);
    CHECK(m.isWaiting());

    // 90.000 s: expires to TimedOut, stops polling, drops queued app.
    t = m.tick(100'000);
    CHECK_FALSE(t.shouldPoll);
    CHECK(t.phaseChanged);
    CHECK(t.timedOutNow);
    CHECK(m.phase() == WakePhase::TimedOut);
    CHECK_FALSE(m.isWaiting());
    CHECK(m.isTimedOut());

    // Late answer at 95 s clears TimedOut -> Idle WITHOUT auto-launching the expired app!
    const auto late = m.onPcOnline();
    CHECK(late.stateChanged);
    CHECK_FALSE(late.queuedApp.has_value());
    CHECK(m.phase() == WakePhase::Idle);
    CHECK_FALSE(m.isTimedOut());

    // Cancel-then-immediate-rewake isolates attempt tokens monotonically.
    const std::uint64_t tok2 = m.start(200'000, /*isMoonlight=*/true, std::string("app-a"));
    CHECK(tok2 > tok1);
    CHECK(m.cancel());
    CHECK_FALSE(m.matchesAttempt(tok2));
    const std::uint64_t tok3 = m.start(200'100, /*isMoonlight=*/true, std::string("app-b"));
    CHECK(tok3 > tok2);
    CHECK_FALSE(m.matchesAttempt(tok2));
    CHECK(m.matchesAttempt(tok3));

    const auto online = m.onPcOnline();
    CHECK(online.stateChanged);
    REQUIRE(online.queuedApp.has_value());
    CHECK(online.queuedApp->appId == "app-b");
    CHECK(online.queuedApp->isMoonlight);
}

TEST_CASE("X-14 PowerLifecycleBridge Satellite wake polls silently at 1 Hz, promotes at 15 s, "
          "times out at 90 s, and accepts late answers",
          "[composer][power][clock][x14]") {
    FakeClock clock(10'000);
    FakeScreenControlTransport transport;
    transport.pcs = {{QStringLiteral("pc-1"), QStringLiteral("Desk"), QStringLiteral("10.0.0.2"),
                      false, true, true, true, true}};
    transport.macById.insert(QStringLiteral("pc-1"), QStringLiteral("AA:BB:CC:DD:EE:FF"));

    int wolSent = 0;
    QString playedSatConn;
    QString playedSatApp;
    PowerLifecycleBridge::Callbacks cbs;
    cbs.sendWakeOnLan = [&](const QString&, const QString&) {
        ++wolSent;
        return true;
    };
    cbs.playSatelliteApp = [&](const QString& c, const QString& a) {
        playedSatConn = c;
        playedSatApp = a;
    };

    PowerLifecycleBridge bridge(&transport, nullptr, cbs, &clock);
    int stateSignals = 0;
    std::vector<std::pair<QString, QString>> timeouts;
    QObject::connect(&bridge, &PowerLifecycleBridge::stateChanged, [&] { ++stateSignals; });
    QObject::connect(
        &bridge, &PowerLifecycleBridge::wakeTimedOut,
        [&](const QString& id, const QString& name) { timeouts.emplace_back(id, name); });

    SECTION("polls silently at 1 Hz (never UserInitiated), transitions at 15 s and 90 s, and "
            "clears late answer without auto-launching") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-42")));
        CHECK(wolSent == 1);
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isStillWaitingPc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakeTimedOutPc(QStringLiteral("pc-1")));
        // MUST use silent reconnect (releasing user hold) — NEVER UserInitiated!
        CHECK(transport.connectRequests.isEmpty());
        CHECK(transport.silentConnectRequests.size() == 1);
        CHECK(transport.silentConnectReleaseHolds == QStringList{QStringLiteral("pc-1")});

        // 1 Hz silent polling ticks at +1 s and +2 s.
        clock.advanceMs(1'000);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(transport.silentConnectRequests.size() == 2);
        CHECK(transport.connectRequests.isEmpty());

        clock.advanceMs(1'000);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(transport.silentConnectRequests.size() == 3);

        // At 15 s: promotes to StillWaiting.
        clock.advanceMs(13'000);
        CHECK(bridge.tickTimeouts());
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(bridge.isStillWaitingPc(QStringLiteral("pc-1")));
        CHECK(transport.silentConnectRequests.size() == 4);

        // Well past old 35 s window: still waiting at 89.999 s.
        clock.advanceMs(74'999);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(bridge.isStillWaitingPc(QStringLiteral("pc-1")));

        // At 90 s: expires to TimedOut, emits wakeTimedOut("pc-1", "Desk"), stops polling.
        const int pollsBeforeTimeout = transport.silentConnectRequests.size();
        clock.advanceMs(1);
        CHECK(bridge.tickTimeouts());
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isStillWaitingPc(QStringLiteral("pc-1")));
        CHECK(bridge.isWakeTimedOutPc(QStringLiteral("pc-1")));
        CHECK(transport.silentConnectRequests.size() == pollsBeforeTimeout);
        REQUIRE(timeouts.size() == 1U);
        CHECK(timeouts[0].first == QStringLiteral("pc-1"));
        CHECK(timeouts[0].second == QStringLiteral("Desk"));

        // Further ticks after timeout do NOT poll.
        clock.advanceMs(5'000);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(transport.silentConnectRequests.size() == pollsBeforeTimeout);

        // Late answer at 95 s clears TimedOut state cleanly WITHOUT launching expired game.
        CHECK(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakeTimedOutPc(QStringLiteral("pc-1")));
        CHECK(playedSatApp.isEmpty());
    }

    SECTION("PC coming live at 60 s launches queued Satellite game") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-42")));
        clock.advanceMs(60'000);
        CHECK(bridge.tickTimeouts()); // 15 s promotion
        CHECK(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK(playedSatConn == QStringLiteral("pc-1"));
        CHECK(playedSatApp == QStringLiteral("game-42"));
    }

    SECTION("cancel-then-immediate-rewake isolates attempt tokens and drops cancelled game") {
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-old")));
        const std::uint64_t firstToken = bridge.wakeAttemptToken(QStringLiteral("pc-1"));
        CHECK(bridge.matchesWakeAttempt(QStringLiteral("pc-1"), firstToken));

        CHECK(bridge.cancelWakePc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.isWakingPc(QStringLiteral("pc-1")));
        CHECK_FALSE(bridge.matchesWakeAttempt(QStringLiteral("pc-1"), firstToken));
        CHECK_FALSE(bridge.cancelWakePc(QStringLiteral("pc-1")));

        // Immediate re-wake gets a strictly newer monotonic token.
        REQUIRE(bridge.wakePc(QStringLiteral("pc-1"), QStringLiteral("game-new")));
        const std::uint64_t secondToken = bridge.wakeAttemptToken(QStringLiteral("pc-1"));
        CHECK(secondToken > firstToken);
        CHECK_FALSE(bridge.matchesWakeAttempt(QStringLiteral("pc-1"), firstToken));
        CHECK(bridge.matchesWakeAttempt(QStringLiteral("pc-1"), secondToken));

        CHECK(bridge.onPcBecameLive(QStringLiteral("pc-1")));
        CHECK(playedSatApp == QStringLiteral("game-new"));
    }
}

TEST_CASE("X-14 manual-IP Moonlight wake polls via /serverinfo, settles online without mDNS, "
          "and dispatches playMoonlightApp",
          "[composer][power][moonlight][x14]") {
    using dish::source::moon::MoonlightManager;
    using dish::test::FakeMoonlightHost;
    using dish::test::spinFor;

    const QString kHostId = QStringLiteral("ml-manual-wake-host");
    auto settings = dish::test::makeSharedSettings();
    dish::test::seedClientIdentity(*settings);

    FakeMoonlightHost host;
    host.uniqueId = kHostId;

    dish::repository::MoonlightHost stored;
    stored.uuid = kHostId;
    stored.name = QStringLiteral("Living Room Moonlight");
    stored.address = QStringLiteral("127.0.0.1");
    stored.httpPort = host.httpPort();
    stored.httpsPort = host.httpsPort();
    stored.serverCertPem = host.certPem();
    stored.macAddress = QStringLiteral("11:22:33:44:55:66");

    dish::repository::MoonlightHostRepository repo(settings);
    repo.upsert(stored);
    MoonlightManager moonlight(settings);
    REQUIRE(moonlight.row(kHostId).has_value());
    REQUIRE_FALSE(moonlight.row(kHostId)->discovered);
    REQUIRE_FALSE(moonlight.row(kHostId)->reachable());

    FakeClock clock(50'000);
    FakeScreenControlTransport transport;

    QString playedMoonHost;
    QString playedMoonApp;
    QString playedSatApp;
    int wolCount = 0;

    PowerLifecycleBridge::Callbacks cbs;
    cbs.sendWakeOnLan = [&](const QString& mac, const QString&) {
        CHECK(mac == QStringLiteral("11:22:33:44:55:66"));
        ++wolCount;
        return true;
    };
    cbs.playSatelliteApp = [&](const QString&, const QString& a) { playedSatApp = a; };
    cbs.playMoonlightApp = [&](const QString& u, const QString& a) {
        playedMoonHost = u;
        playedMoonApp = a;
    };

    SECTION("manual-IP /serverinfo probe settles waking Moonlight host online and launches app") {
        PowerLifecycleBridge bridge(&transport, &moonlight, cbs, &clock);
        REQUIRE(bridge.wakePc(kHostId, QStringLiteral("101")));
        CHECK(wolCount == 1);
        CHECK(transport.connectRequests.isEmpty());
        CHECK(transport.silentConnectRequests.isEmpty());

        // Real loopback plain+TLS /serverinfo probe settles without any mDNS discovery.
        REQUIRE(spinFor([&] { return !bridge.isWakingPc(kHostId); }));
        const auto row = moonlight.row(kHostId);
        REQUIRE(row.has_value());
        CHECK_FALSE(row->discovered);
        CHECK(row->probeAnswered);
        CHECK(row->reachable());
        CHECK(playedMoonHost == kHostId);
        CHECK(playedMoonApp == QStringLiteral("101"));
        CHECK(playedSatApp.isEmpty());
    }

    SECTION("offline Moonlight host polls at 1 Hz, times out at 90 s, and late manual-IP answer "
            "clears failure without auto-launching") {
        int probeCount = 0;
        cbs.probeMoonlightHost = [&](const QString& u) {
            CHECK(u == kHostId);
            ++probeCount;
        };
        PowerLifecycleBridge bridge(&transport, &moonlight, cbs, &clock);
        std::vector<std::pair<QString, QString>> timeouts;
        QObject::connect(
            &bridge, &PowerLifecycleBridge::wakeTimedOut,
            [&](const QString& u, const QString& name) { timeouts.emplace_back(u, name); });

        REQUIRE(bridge.wakePc(kHostId, QStringLiteral("202")));
        CHECK(probeCount == 1);

        clock.advanceMs(1'000);
        CHECK_FALSE(bridge.tickTimeouts());
        CHECK(probeCount == 2);

        clock.advanceMs(14'000);
        CHECK(bridge.tickTimeouts());
        CHECK(bridge.isStillWaitingPc(kHostId));
        CHECK(probeCount == 3);

        clock.advanceMs(75'000);
        CHECK(bridge.tickTimeouts());
        CHECK_FALSE(bridge.isWakingPc(kHostId));
        CHECK(bridge.isWakeTimedOutPc(kHostId));
        REQUIRE(timeouts.size() == 1U);
        CHECK(timeouts[0].first == kHostId);
        CHECK(timeouts[0].second == QStringLiteral("Living Room Moonlight"));

        // Late real manual-IP probe answer after 90 s clears TimedOut WITHOUT launching app 202.
        moonlight.probe(kHostId);
        REQUIRE(spinFor([&] {
            const auto r = moonlight.row(kHostId);
            return r.has_value() && r->reachable();
        }));
        CHECK_FALSE(bridge.isWakeTimedOutPc(kHostId));
        CHECK(playedMoonApp.isEmpty());
    }
}

TEST_CASE("X-14 D-116 Play cards, SavedConnectionGrid cards, and wakeTimedOut notifications",
          "[qml][play][power][x14]") {
    using dish::source::moon::MoonlightManager;

    FakeClock clock(1'000);
    FakeScreenControlTransport transport;
    transport.pcs = {{QStringLiteral("sat-1"), QStringLiteral("Desk PC"),
                      QStringLiteral("10.0.0.10"), false, true, true, false, true}};
    transport.macById.insert(QStringLiteral("sat-1"), QStringLiteral("AA:BB:CC:DD:EE:01"));

    auto settings = dish::test::makeSharedSettings();
    dish::repository::MoonlightHost mhost;
    mhost.uuid = QStringLiteral("ml-1");
    mhost.name = QStringLiteral("Couch PC");
    mhost.address = QStringLiteral("10.0.0.20");
    mhost.serverCertPem =
        QStringLiteral("-----BEGIN CERTIFICATE-----\nTEST\n-----END CERTIFICATE-----");
    mhost.macAddress = QStringLiteral("AA:BB:CC:DD:EE:02");
    dish::repository::MoonlightHostRepository mrepo(settings);
    mrepo.upsert(mhost);
    MoonlightManager moonlight(settings);

    // Build a minimal MultiStreamController stack over FakeScreenControlTransport + FakeClock.
    dish::arch::Observable<ActivePlayTarget> activePlayTarget{ActivePlayTarget{}};
    ScreenSessionRegistry registry(&transport, nullptr, &clock, &activePlayTarget);
    CastSessionCoordinator cast(&transport, &registry);
    PowerLifecycleBridge power(&transport, &moonlight, {}, &clock);
    MediaPipelineSupervisor media(nullptr, nullptr);
    MoonlightPlayCoordinator moonPlay(&moonlight, nullptr, media.frameExchange(),
                                      &media.videoCapabilities());
    AudioVideoSettingsController avSettings(nullptr, nullptr, &media.videoCapabilities());
    AppLibraryCoordinator library(&transport, &moonlight);
    InputOwnershipCoordinator input(nullptr, &moonlight, media.frameExchange(), nullptr, nullptr,
                                    nullptr, &activePlayTarget);
    StreamLifecycleReconciler reconciler(nullptr, &transport, &registry, &media, &avSettings,
                                         &moonPlay, &input);
    ScreenSessionCommandExecutor executor(nullptr, &transport, &registry, &cast, &moonPlay, &media,
                                          &avSettings, &input, &power, &reconciler);
    MultiStreamController controller(MultiStreamController::Dependencies{nullptr,
                                                                         &transport,
                                                                         &moonlight,
                                                                         &registry,
                                                                         &cast,
                                                                         &moonPlay,
                                                                         &media,
                                                                         &avSettings,
                                                                         &library,
                                                                         &input,
                                                                         &power,
                                                                         &reconciler,
                                                                         &executor,
                                                                         &activePlayTarget,
                                                                         {}});

    int wolCount = 0;
    PowerLifecycleBridge::Callbacks cbs;
    cbs.sendWakeOnLan = [&](const QString&, const QString&) {
        ++wolCount;
        return true;
    };
    cbs.probeMoonlightHost = [](const QString&) {};
    power.setCallbacks(cbs);

    dish::source::DishNotifications notifications;
    std::vector<dish::models::DishNotification> posted;
    QObject::connect(&notifications, &dish::source::DishNotifications::notificationPosted,
                     [&](const dish::models::DishNotification& n) { posted.push_back(n); });
    dish::qml::PlayViewModel playVm(&controller, &notifications);

    REQUIRE(power.wakePc(QStringLiteral("sat-1")));
    REQUIRE(power.wakePc(QStringLiteral("ml-1")));

    // t = 0..14 s: Waking…, muted words + primary spinner, tiles disabled, tonal Cancel!
    const auto findCard = [&](const QString& id) {
        const QVariantList cards = playVm.playCards();
        for (const QVariant& item : cards) {
            const QVariantMap m = item.toMap();
            if (m.value(QStringLiteral("connectionId")).toString() == id) { return m; }
        }
        return QVariantMap{};
    };
    for (const QString& id : {QStringLiteral("sat-1"), QStringLiteral("ml-1")}) {
        const QVariantMap card = findCard(id);
        REQUIRE_FALSE(card.isEmpty());
        CHECK(card.value(QStringLiteral("statusText")).toString() == QStringLiteral("Waking…"));
        CHECK(card.value(QStringLiteral("statusTone")).toString() == QStringLiteral("muted"));
        CHECK(card.value(QStringLiteral("statusSpinner")).toBool());
        CHECK_FALSE(card.value(QStringLiteral("tilesEnabled")).toBool());
        CHECK(card.value(QStringLiteral("fixText")).toString() == QStringLiteral("Cancel"));
        CHECK(card.value(QStringLiteral("fixAction")).toString() == QStringLiteral("cancelWake"));
        CHECK(card.value(QStringLiteral("fixFilled")).toBool());
    }

    // t = 15 s: promotes to "Still waiting for the PC" while keeping tiles disabled + tonal Cancel.
    clock.advanceMs(15'000);
    CHECK(power.tickTimeouts());
    for (const QString& id : {QStringLiteral("sat-1"), QStringLiteral("ml-1")}) {
        const QVariantMap card = findCard(id);
        CHECK(card.value(QStringLiteral("statusText")).toString() ==
              QStringLiteral("Still waiting for the PC"));
        CHECK(card.value(QStringLiteral("wakeStillWaiting")).toBool());
        CHECK_FALSE(card.value(QStringLiteral("tilesEnabled")).toBool());
        CHECK(card.value(QStringLiteral("fixFilled")).toBool());
    }

    // Saved PC cards (P31) carry waking / wakeStillWaiting flags for both Satellite & Moonlight.
    dish::qml::ConnectionListModel connModel;
    dish::composer::ConnectionRow satRow;
    satRow.id = "sat-1";
    satRow.label = "Desk PC";
    satRow.ip = "10.0.0.10";
    satRow.trust = dish::reducer::SatelliteTrust::Paired;
    satRow.live = dish::reducer::UiLinkState::Disconnected;
    connModel.setRows({satRow});
    const QVariantList savedCards = dish::qml::projectSavedConnectionCards(
        connModel, moonlight.rows(), [](const QString&) { return 0; }, false, &power);
    REQUIRE(savedCards.size() == 2);
    for (const QVariant& item : savedCards) {
        const QVariantMap row = item.toMap();
        CHECK(row.value(QStringLiteral("waking")).toBool());
        CHECK(row.value(QStringLiteral("wakeStillWaiting")).toBool());
    }

    // t = 90 s: timeout card shows "{s} didn't wake up…" + "Try again" AND posts actionable toast.
    clock.advanceMs(75'000);
    CHECK(power.tickTimeouts());
    for (const QString& id : {QStringLiteral("sat-1"), QStringLiteral("ml-1")}) {
        const QVariantMap card = findCard(id);
        CHECK(card.value(QStringLiteral("wakeTimedOut")).toBool());
        CHECK(card.value(QStringLiteral("statusText"))
                  .toString()
                  .contains(QStringLiteral("didn't wake up")));
        CHECK(card.value(QStringLiteral("fixText")).toString() == QStringLiteral("Try again"));
        CHECK(card.value(QStringLiteral("fixAction")).toString() == QStringLiteral("wake"));
    }
    REQUIRE(posted.size() == 2U);
    CHECK(posted[0].kind == QStringLiteral("host.wakeTimedOut"));
    CHECK(posted[0].actionLabel == QStringLiteral("Try again"));
    CHECK(posted[0].message.contains(QStringLiteral("didn't wake up")));

    // Invoking the toast's "Try again" action restarts Wake-on-LAN cleanly.
    const int wolBeforeRetry = wolCount;
    notifications.invokeAction(posted[0].actionToken);
    CHECK(wolCount == wolBeforeRetry + 1);
}
