// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SoundAloneMediaBridge.h"
#include "composer/StreamTelemetryCollector.h"
#include "fakes/FakeClock.h"
#include "fakes/FakeSystemMediaControls.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::composer;
using namespace dish::test;

TEST_CASE("SoundAloneMediaBridge enforces 10-minute still-picture wake hold and sound-alone MPRIS",
          "[composer][media][soundalone]") {
    FakeClock clock(100'000);
    FakeSystemMediaControls controls;
    SoundAloneMediaBridge bridge(&clock, &controls);

    QString playReqId;
    QString pauseReqId;
    int raiseCount = 0;
    bridge.setRaiseWindowHandler([&] { ++raiseCount; });
    QObject::connect(&bridge, &SoundAloneMediaBridge::playRequested,
                     [&](const QString& id) { playReqId = id; });
    QObject::connect(&bridge, &SoundAloneMediaBridge::pauseRequested,
                     [&](const QString& id) { pauseReqId = id; });

    // 1. Sound-alone: MPRIS Playing, tray PC name populated, display wake hold MUST stay false.
    SoundAloneMediaBridge::ActiveMediaInfo soundOnly;
    soundOnly.active = true;
    soundOnly.hasVideo = false;
    soundOnly.hasAudio = true;
    soundOnly.connectionId = QStringLiteral("pc-1");
    soundOnly.displayName = QStringLiteral("Living Room");
    bridge.syncState(soundOnly);

    CHECK(controls.state() == dish::source::screen::SystemMediaPlaybackState::Playing);
    CHECK(controls.lastTitle() == QStringLiteral("Living Room"));
    CHECK(bridge.soundAlonePcName().value() == "Living Room");
    CHECK_FALSE(bridge.screenPictureAwake().value());

    controls.triggerPause();
    CHECK(pauseReqId == QStringLiteral("pc-1"));
    controls.triggerRaise();
    CHECK(raiseCount == 1);

    // 2. Picture visible + arriving frames arms 10-minute display wake hold, expires at 10 min.
    SoundAloneMediaBridge::ActiveMediaInfo video;
    video.active = true;
    video.hasVideo = true;
    video.hasAudio = true;
    video.connectionId = QStringLiteral("pc-1");
    video.displayName = QStringLiteral("Living Room");
    video.anyPlaySurfaceOpen = true;

    bridge.setPlaySurfaceVisible(true, video);
    bridge.noteFrameArrived(video);
    CHECK(bridge.screenPictureAwake().value());
    CHECK(bridge.soundAlonePcName().value().empty());
    CHECK(controls.state() == dish::source::screen::SystemMediaPlaybackState::Inactive);

    clock.advanceMs(9LL * 60LL * 1000LL);
    bridge.updatePictureWakeHold(video);
    CHECK(bridge.screenPictureAwake().value());

    clock.advanceMs(2LL * 60LL * 1000LL);
    bridge.updatePictureWakeHold(video);
    CHECK_FALSE(bridge.screenPictureAwake().value());

    // New frame re-arms the wake hold.
    bridge.noteFrameArrived(video);
    CHECK(bridge.screenPictureAwake().value());
}

TEST_CASE("StreamTelemetryCollector merges metadata, rolling loss window, and cursor mailbox",
          "[composer][media][telemetry]") {
    StreamTelemetryCollector collector;

    dish::models::CapabilitiesDto caps;
    caps.hostScreenDetail.strategyActive = QStringLiteral("virtual");
    caps.hostScreenDetail.encoderName = QStringLiteral("nvenc");
    caps.hostSoundDetail.strategyActive = QStringLiteral("virtual_device");

    dish::models::ScreenStateDto state;
    dish::models::ScreenStreamDto stream;
    dish::models::StreamVideoDto vid;
    vid.codec = QStringLiteral("hevc");
    vid.width = 2560;
    vid.height = 1440;
    vid.hdr = QStringLiteral("hdr10");
    stream.video = vid;
    state.stream = stream;

    collector.updateMetadata(caps, state);

    dish::screen::ViewerCounters counters;
    counters.captureUs.store(1'500U, std::memory_order_relaxed);
    counters.encodeUs.store(2'200U, std::memory_order_relaxed);
    counters.roundTripUs.store(4'000U, std::memory_order_relaxed);
    counters.decode10us.store(120U, std::memory_order_relaxed);
    counters.shownPerSecond.store(120ULL, std::memory_order_relaxed);
    counters.bitsPerSecond.store(35'000'000ULL, std::memory_order_relaxed);

    dish::source::screen::PictureStats pic;
    pic.width = 2560U;
    pic.height = 1440U;
    pic.fps10x = 1200U;
    collector.publish(&counters, pic, true);

    const auto snap = collector.snapshot();
    CHECK(snap.videoWidth == 2560U);
    CHECK(snap.videoHeight == 1440U);
    CHECK(snap.fps == 120U);
    CHECK(snap.hdrActive);
    CHECK(snap.clientDecodeUs == 1'200U);
    CHECK(snap.encoderBackend == "nvenc");

    // 5-sample rolling packet loss window.
    collector.recordLossSample(100ULL, 0ULL);
    CHECK_FALSE(collector.hasLossSample());
    collector.recordLossSample(190ULL, 10ULL);
    CHECK(collector.hasLossSample());
    CHECK(collector.rollingLossPercent() > 9.9);
    CHECK(collector.rollingLossPercent() < 10.1);

    // Cursor mailbox version deduplication.
    dish::source::screen::VideoFrameExchange exchange;
    std::uint32_t lastVer = 0U;
    counters.cursorMailbox.publishStandard(true, 100, 200, 1U, 3U);
    StreamTelemetryCollector::syncCursorMailbox(&counters, exchange, lastVer);
    CHECK(lastVer > 0U);
    dish::screen::CursorShapeSnapshot outCursor{};
    REQUIRE(exchange.cursorMailbox().read(outCursor));
    CHECK(outCursor.active);
    CHECK(outCursor.x == 100);
    CHECK(outCursor.y == 200);
}

TEST_CASE("SoundAloneMediaBridge clears external media control handlers on destruction",
          "[composer][media][soundalone][lifecycle]") {
    FakeClock clock(100'000);
    FakeSystemMediaControls controls;
    int raiseCount = 0;
    {
        SoundAloneMediaBridge bridge(&clock, &controls);
        bridge.setRaiseWindowHandler([&] { ++raiseCount; });
        SoundAloneMediaBridge::ActiveMediaInfo soundOnly;
        soundOnly.active = true;
        soundOnly.hasVideo = false;
        soundOnly.hasAudio = true;
        soundOnly.connectionId = QStringLiteral("pc-1");
        bridge.syncState(soundOnly);
        controls.triggerRaise();
        CHECK(raiseCount == 1);
    }
    // Bridge destroyed: firing any callback on the surviving port must be a safe no-op.
    controls.triggerPlay();
    controls.triggerPause();
    controls.triggerRaise();
    CHECK(raiseCount == 1);
}
