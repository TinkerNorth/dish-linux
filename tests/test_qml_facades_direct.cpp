// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Direct unit tests for the harmonized 10 QML bounded-context facades and
// isolated 2 Hz PlayTelemetryModel leaf — constructed without AppModel.

#include "composer/ApplyBindingCoordinator.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/PlayInputViewModel.h"
#include "qml/PlayOverlayController.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/UiPreferenceStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <memory>

TEST_CASE("PlayTelemetryModel 2 Hz updates emit ONLY telemetryChanged, never "
          "PlayViewModel::screenStateChanged",
          "[qml][facades][telemetry]") {
    dish::qml::PlayViewModel play(dish::qml::PlayViewModel::Deps{});

    int playStateSignals = 0;
    int telemetrySignals = 0;
    QObject::connect(&play, &dish::qml::PlayViewModel::screenStateChanged,
                     [&playStateSignals]() { ++playStateSignals; });
    QObject::connect(play.telemetry(), &dish::qml::PlayTelemetryModel::telemetryChanged,
                     [&telemetrySignals]() { ++telemetrySignals; });

    play.telemetry()->applySnapshot(
        QVariantMap{{QStringLiteral("line1"), QStringLiteral("1920x1080 · 60 fps")},
                    {QStringLiteral("line2"), QStringLiteral("HEVC · Virtual")},
                    {QStringLiteral("hdrActive"), true},
                    {QStringLiteral("soundPlaying"), true},
                    {QStringLiteral("soundChannels"), 6}},
        QStringLiteral("1920x1080 60 fps"));

    CHECK(telemetrySignals == 1);
    CHECK(playStateSignals == 0);
    CHECK(play.telemetry()->line1() == QStringLiteral("1920x1080 · 60 fps"));
    CHECK(play.telemetry()->hdrActive());
    CHECK(play.telemetry()->soundChannels() == 6);
    CHECK(play.telemetry()->pictureFigures() == QStringLiteral("1920x1080 60 fps"));
}

TEST_CASE("PlayOverlayController and PlayInputViewModel operate cleanly without AppModel",
          "[qml][facades][play]") {
    dish::qml::PlayOverlayController overlay;
    CHECK_FALSE(overlay.chromeInteractive());

    overlay.summonOverlay(QStringLiteral("resumeBtn"));
    CHECK(overlay.commandOverlayOpen());
    CHECK(overlay.chromeInteractive());

    overlay.openSubDrawer(QStringLiteral("videoStream"), QStringLiteral("videoBtn"));
    CHECK(overlay.activeSubDrawer() == QStringLiteral("videoStream"));
    CHECK_FALSE(overlay.commandOverlayOpen());

    CHECK(overlay.handleBack(QStringLiteral("gamepadBack"), true) ==
          QStringLiteral("returnedToOverlay"));
    CHECK(overlay.commandOverlayOpen());

    overlay.toggleChromeChord();
    CHECK_FALSE(overlay.chromeInteractive());

    dish::qml::PlayInputViewModel input;
    CHECK_FALSE(input.pointerLocked());
    CHECK(input.playInputMode() == QStringLiteral("game"));
    input.setPointerLockedForTest(true);
    CHECK(input.pointerLocked());
    input.setInputModeForTest(QStringLiteral("desktop"));
    CHECK(input.playInputMode() == QStringLiteral("desktop"));
    input.togglePlayInputMode();
    CHECK(input.playInputMode() == QStringLiteral("game"));
}

TEST_CASE("StreamSettingsViewModel 4-tier cascade works directly over StreamQuickSettingsStore",
          "[qml][facades][stream-settings]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    dish::source::StreamQuickSettingsStore store(std::make_unique<QSettings>(
        dir.path() + QStringLiteral("/stream.ini"), QSettings::IniFormat));

    QVariantMap activeWindow{{QStringLiteral("pcId"), QStringLiteral("mid:pc1")},
                             {QStringLiteral("appId"), QStringLiteral("steam:1091500")},
                             {QStringLiteral("isMoonlight"), false}};
    dish::qml::StreamSettingsViewModel vm(dish::qml::StreamSettingsViewModel::Deps{
        nullptr, &store, {}, [&activeWindow]() { return activeWindow; }});

    dish::screen::DisplayProbeSnapshot disp;
    disp.width = 2560;
    disp.height = 1440;
    disp.refreshHz = 165;
    disp.hdr10 = true;
    vm.setTestDisplayProbe(disp);
    CHECK(vm.resolvedAutoDisplaySummary().contains(QStringLiteral("2560")));
    CHECK(vm.resolvedAutoDisplaySummary().contains(QStringLiteral("165 Hz")));

    vm.setGlobalStreamSettings(QVariantMap{{QStringLiteral("resolution"), QStringLiteral("1440p")},
                                           {QStringLiteral("maxFps"), 120},
                                           {QStringLiteral("hdr"), QStringLiteral("off")}});
    CHECK(vm.globalStreamSettings().value(QStringLiteral("resolution")).toString() ==
          QStringLiteral("1440p"));
    CHECK(vm.globalStreamSettings().value(QStringLiteral("maxFps")).toInt() == 120);
    CHECK(vm.globalStreamSettings().value(QStringLiteral("hdr")).toString() ==
          QStringLiteral("sdr"));

    vm.setPcStreamSettings(QStringLiteral("mid:pc1"),
                           QVariantMap{{QStringLiteral("codec"), QStringLiteral("av1")}});
    CHECK(vm.hasPcStreamOverrides(QStringLiteral("mid:pc1")));
    CHECK(
        vm.pcStreamSettings(QStringLiteral("mid:pc1")).value(QStringLiteral("codec")).toString() ==
        QStringLiteral("av1"));

    vm.setLiveStreamSettings(
        QVariantMap{{QStringLiteral("pacing"), QStringLiteral("lowest_latency")},
                    {QStringLiteral("maxFps"), 90}});
    CHECK(vm.liveStreamSettings().value(QStringLiteral("maxFps")).toInt() == 90);
    CHECK(vm.saveLiveSettingsForGame());
    CHECK(vm.hasGameStreamOverrides(QStringLiteral("mid:pc1"), QStringLiteral("steam:1091500")));
}

TEST_CASE("SettingsViewModel, AppLibraryViewModel, ConnectionsViewModel, ApplyBindingViewModel, "
          "and UpdateViewModel construct cleanly without AppModel",
          "[qml][facades]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    dish::source::UiPreferenceStore uiPrefs(
        std::make_unique<QSettings>(dir.path() + QStringLiteral("/ui.ini"), QSettings::IniFormat));

    dish::qml::SettingsViewModel settings(dish::qml::SettingsViewModel::Deps{
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &uiPrefs, {}, {}});
    CHECK(settings.donateSponsorsUrl().startsWith(QStringLiteral("https://")));
    CHECK(settings.donateKofiUrl().startsWith(QStringLiteral("https://")));
    CHECK(settings.donateBmacUrl().startsWith(QStringLiteral("https://")));
    settings.setPlayTelemetryHudMode(QStringLiteral("compact"));
    CHECK(settings.playTelemetryHudEnabled());
    CHECK(settings.playTelemetryHudMode() == QStringLiteral("compact"));

    dish::qml::AppLibraryViewModel library(nullptr, nullptr);
    library.setTestAppsFor(
        QStringLiteral("mid:pc1"),
        QVariantList{QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:1")},
                                 {QStringLiteral("name"), QStringLiteral("Portal 2")},
                                 {QStringLiteral("category"), QStringLiteral("game")}}});
    library.bindAppLibraryPc(QStringLiteral("mid:pc1"));
    CHECK(library.appLibraryModel()->totalCount() == 1);
    library.toggleAppFavorite(QStringLiteral("mid:pc1"), QStringLiteral("steam:1"));
    CHECK(library.isAppFavorite(QStringLiteral("mid:pc1"), QStringLiteral("steam:1")));

    dish::qml::ConnectionsViewModel connections(dish::qml::ConnectionsViewModel::Deps{});
    connections.testAddDiscoveredPc(QStringLiteral("mid:s1"), QStringLiteral("Studio"),
                                    QStringLiteral("10.0.0.2"));
    CHECK(connections.foundCount() == 1);
    connections.requestReversePairing(QStringLiteral("mid:s1"));
    const QString pin1 = connections.reversePairing().value(QStringLiteral("pin")).toString();
    connections.requestReversePairing(QStringLiteral("mid:s1"));
    const QString pin2 = connections.reversePairing().value(QStringLiteral("pin")).toString();
    CHECK(pin1.length() == 4);
    CHECK(pin2.length() == 4);
    CHECK(pin1 != pin2);

    dish::composer::ApplyBindingCoordinator applyCoord;
    dish::qml::ApplyBindingViewModel applyVm(&applyCoord);
    CHECK_FALSE(applyVm.applyInFlight());
    CHECK(applyVm.applyConnectionState() == QStringLiteral("pending"));

    dish::qml::UpdateViewModel flatpakUpdates(nullptr, nullptr, []() { return true; }, {});
    CHECK(flatpakUpdates.updatePhase() == QStringLiteral("disabled"));
    CHECK_FALSE(flatpakUpdates.updateChecksEnabled());
}
