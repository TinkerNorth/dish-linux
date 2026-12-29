// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AudioVideoSettingsController.h"
#include "fakes/FakeDisplayTopologyPort.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <atomic>
#include <chrono>
#include <thread>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("AudioVideoSettingsController uses injected display topology, link probe, and D-110 "
          "domain-isolated Video/Audio overrides",
          "[composer][settings]") {
    dish::source::StreamQuickSettingsStore store;
    dish::source::screen::VideoCapabilities caps;
    FakeDisplayTopologyPort display;
    dish::screen::DisplayProbeSnapshot snap;
    snap.width = 2560;
    snap.height = 1440;
    snap.refreshHz = 120;
    snap.hdr10 = true;
    snap.chroma444Supported = true;
    display.setSnapshot(snap);

    std::atomic<bool> probedAudioRan{false};
    AudioVideoSettingsController ctrl(
        nullptr, &store, &caps, nullptr, &display,
        [](const QString&) { return QStringLiteral("ethernet"); },
        [&](std::uint32_t, DishPipeWireProbeCancel*) {
            probedAudioRan.store(true, std::memory_order_release);
            return dish::source::screen::AudioOutputProbeResult{true, 6,
                                                                QStringLiteral("Fake 5.1 DAC")};
        });

    int displaySignals = 0;
    QObject::connect(&ctrl, &AudioVideoSettingsController::displayCapabilitiesChanged,
                     [&] { ++displaySignals; });

    CHECK(ctrl.currentDisplayProbe().width == 2560);
    CHECK(ctrl.currentDisplayProbe().refreshHz == 120);
    snap.refreshHz = 144;
    display.setSnapshot(snap);
    CHECK(displaySignals == 1);
    CHECK(ctrl.currentDisplayProbe().refreshHz == 144);

    // Wait briefly for instant fake audio probe completion on Qt event loop.
    QElapsedTimer waitTimer;
    waitTimer.start();
    while (!probedAudioRan.load(std::memory_order_acquire) && waitTimer.elapsed() < 1000) {
        QCoreApplication::processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    QCoreApplication::processEvents();
    CHECK(probedAudioRan.load(std::memory_order_acquire));

    // D-110: live Video mutation must NOT clobber live Audio mutation and vice versa.
    dish::screen::StreamSettingsOverride videoPatch;
    videoPatch.maxFps = 120;
    videoPatch.codec = dish::screen::CodecPreference::Hevc;
    ctrl.applyLiveVideoSettings(videoPatch, QStringLiteral("pc-1"), QStringLiteral("app-1"));

    dish::screen::StreamSettingsOverride audioPatch;
    audioPatch.audioChannels = 6;
    ctrl.applyLiveAudioSettings(audioPatch, QStringLiteral("pc-1"), QStringLiteral("app-1"));

    const auto both =
        ctrl.resolvedStreamSettingsFor(QStringLiteral("pc-1"), QStringLiteral("app-1"), true);
    CHECK(both.effective.maxFps == 120);
    CHECK(both.effective.codec == dish::screen::CodecPreference::Hevc);
    CHECK(both.effective.audioChannels == 6);

    // Resetting ONLY live Video keeps live Audio intact.
    ctrl.resetLiveVideoSettings(QStringLiteral("pc-1"), QStringLiteral("app-1"));
    const auto afterVideoReset =
        ctrl.resolvedStreamSettingsFor(QStringLiteral("pc-1"), QStringLiteral("app-1"), true);
    CHECK(afterVideoReset.effective.audioChannels == 6);
    CHECK(afterVideoReset.effective.codec == dish::screen::CodecPreference::Auto);

    // AUD-11: buildLiveQuickSettingsWrite omits video:"self" during Sound-Alone!
    const auto soundAloneWrite = AudioVideoSettingsController::buildLiveQuickSettingsWrite(
        afterVideoReset, true, /*streamHasVideo=*/false);
    CHECK_FALSE(soundAloneWrite.video.has_value());
    CHECK(soundAloneWrite.quickSettings.has_value());

    const auto withVideoWrite = AudioVideoSettingsController::buildLiveQuickSettingsWrite(
        afterVideoReset, true, /*streamHasVideo=*/true);
    CHECK(withVideoWrite.video == std::optional<QString>(QStringLiteral("self")));

    // buildViewerOffer calls injected link probe (0 /sys/class/net or POSIX sockets!).
    const auto offer = ctrl.buildViewerOffer(QStringLiteral("pc-1"), 42000, "abcd");
    CHECK(offer.port == 42000);
    CHECK(offer.link == QStringLiteral("ethernet"));
}
