// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CastSessionCoordinator.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MoonlightPlayCoordinator.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionCommandExecutor.h"
#include "composer/ScreenSessionRegistry.h"
#include "composer/StreamLifecycleReconciler.h"
#include "core/screen/ScreenWire.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeDisplayTopologyPort.h"
#include "fakes/FakeOfflineAppLibraryRepository.h"
#include "fakes/FakeScreenControlTransport.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("Flat-DI MultiStreamController executes v8 join/create/takeover/audio-route and "
          "enforces MS-LIN-01 grace + AdminStopped StayDown",
          "[composer][multistream][seam]") {
    FakeClock clock(50'000);
    FakeScreenControlTransport transport;
    transport.pcs = {
        {QStringLiteral("pc-v8"), QStringLiteral("Gaming Rig"), QStringLiteral("10.0.0.10"), true,
         true, true, true, true},
    };
    FakeDisplayTopologyPort display;
    dish::screen::DisplayProbeSnapshot dsnap;
    dsnap.width = 1920;
    dsnap.height = 1080;
    dsnap.refreshHz = 60;
    display.setSnapshot(dsnap);
    FakeOfflineAppLibraryRepository offlineRepo;
    dish::source::StreamQuickSettingsStore quickStore;

    dish::arch::Observable<ActivePlayTarget> activeTarget{ActivePlayTarget{}};
    ScreenSessionRegistry registry(&transport, &clock, nullptr, &activeTarget);
    CastSessionCoordinator cast(&transport, &registry);
    PowerLifecycleBridge power(&transport, nullptr, {}, &clock);
    MediaPipelineSupervisor media(nullptr, nullptr);
    MoonlightPlayCoordinator moonlightPlay(nullptr, nullptr, media.frameExchange(),
                                           &media.videoCapabilities());
    AudioVideoSettingsController settings(
        nullptr, &quickStore, &media.videoCapabilities(), nullptr, &display,
        [](const QString&) { return QStringLiteral("ethernet"); },
        [](std::uint32_t, DishPipeWireProbeCancel*) {
            return dish::source::screen::AudioOutputProbeResult{true, 2, QStringLiteral("Stereo")};
        });
    AppLibraryCoordinator library(&transport, nullptr, &offlineRepo);
    InputOwnershipCoordinator input(nullptr, nullptr, media.frameExchange(), nullptr, nullptr,
                                    nullptr, &activeTarget);
    StreamLifecycleReconciler reconciler(nullptr, &transport, &registry, &media, &settings,
                                         &moonlightPlay, &input);
    ScreenSessionCommandExecutor executor(nullptr, &transport, &registry, &cast, &moonlightPlay,
                                          &media, &settings, &input, &power, &reconciler);

    MultiStreamController::Dependencies deps;
    deps.transport = &transport;
    deps.registry = &registry;
    deps.cast = &cast;
    deps.moonlightPlay = &moonlightPlay;
    deps.media = &media;
    deps.settings = &settings;
    deps.library = &library;
    deps.input = &input;
    deps.power = &power;
    deps.reconciler = &reconciler;
    deps.executor = &executor;
    deps.activePlayTarget = &activeTarget;

    MultiStreamController ctrl(std::move(deps));

    // Seed displays/sessions and verify 5-tier Join target resolution (MS-LIN-04).
    auto& rec = registry.ensure(QStringLiteral("pc-v8"));
    dish::models::MultiStreamSessionSummaryDto sess;
    sess.displayId = QStringLiteral("disp-2");
    sess.joinable = true;
    sess.isOwn = false;
    rec.sessions.push_back(sess);

    ctrl.joinExistingStream(QStringLiteral("pc-v8"), QString());
    REQUIRE(transport.streamCreates.size() == 1U);
    CHECK(transport.streamCreates[0].request.displayMode == QStringLiteral("attach"));
    CHECK(transport.streamCreates[0].request.displayId == QStringLiteral("disp-2"));

    // Create virtual stream passes virtual dimensions.
    ctrl.createVirtualStream(QStringLiteral("pc-v8"), QStringLiteral("desktop"));
    REQUIRE(transport.streamCreates.size() == 2U);
    CHECK(transport.streamCreates[1].request.displayMode == QStringLiteral("create_virtual"));
    CHECK(transport.streamCreates[1].request.virtualWidth == 1920);

    // TakeOver passes takeOver=true.
    ctrl.takeOverStream(QStringLiteral("pc-v8"), QString(), QStringLiteral("steam-1"));
    REQUIRE(transport.streamCreates.size() == 3U);
    CHECK(transport.streamCreates[2].request.takeOver);
    CHECK(transport.streamCreates[2].request.displayId == QStringLiteral("disp-2"));

    // Activate v8 stream via HTTP 201 reply & verify MS-LIN-01 grace immunity.
    dish::models::MultiStreamResponseDto created;
    created.httpStatus = 201;
    created.reachable = true;
    dish::models::MultiStreamInfoDto info;
    info.streamId = QStringLiteral("ms-77");
    info.displayId = QStringLiteral("disp-2");
    info.hasVideo = true;
    info.hasAudio = true;
    created.stream = info;
    ctrl.applyMultiStreamResponseForTest(QStringLiteral("pc-v8"), created);
    CHECK(registry.find(QStringLiteral("pc-v8"))->activeMultiStreamId == QStringLiteral("ms-77"));

    // Stale legacy video.on == "none" poll within grace window MUST keep activeMultiStreamId!
    dish::models::ScreenStateDto staleLegacy;
    staleLegacy.video.on = QStringLiteral("none");
    reconciler.reconcileStream(QStringLiteral("pc-v8"), staleLegacy);
    CHECK(registry.find(QStringLiteral("pc-v8"))->activeMultiStreamId == QStringLiteral("ms-77"));

    // v8 4-mode audio routing sends PATCH /api/screen/streams/:id.
    ctrl.setSoundRoute(QStringLiteral("pc-v8"), QStringLiteral("both"));
    REQUIRE(transport.streamPatches.size() == 1U);
    CHECK(transport.streamPatches[0].streamId == QStringLiteral("ms-77"));
    CHECK(transport.streamPatches[0].request.audioRoute ==
          std::optional<QString>(QStringLiteral("both")));

    // ERR-WIRE-13: AdminStopped (14) clears activeMultiStreamId & emits adminStoppedStream.
    QString stoppedConn;
    QObject::connect(&ctrl, &MultiStreamController::adminStoppedStream,
                     [&](const QString& c, const QString&) { stoppedConn = c; });
    reconciler.handleStreamEndedOnWire(
        QStringLiteral("pc-v8"), static_cast<std::uint8_t>(dish::screen::EndReason::AdminStopped));
    CHECK(stoppedConn == QStringLiteral("pc-v8"));
    CHECK(registry.find(QStringLiteral("pc-v8"))->activeMultiStreamId.isEmpty());
    CHECK(registry.find(QStringLiteral("pc-v8"))->localPictureEnd ==
          dish::screen::PlayEndKind::AdminStopped);

    // InputOwnershipCoordinator auto/user mode transitions without upward callbacks.
    input.syncAutoModeFromApp(true);
    CHECK(input.isDesktopInputMode());
    input.setPlayInputMode(QStringLiteral("game"), true);
    CHECK_FALSE(input.isDesktopInputMode());
    input.syncAutoModeFromApp(true); // user override wins
    CHECK_FALSE(input.isDesktopInputMode());
    input.resetSessionInputState();
    input.syncAutoModeFromApp(true);
    CHECK(input.isDesktopInputMode());
}
