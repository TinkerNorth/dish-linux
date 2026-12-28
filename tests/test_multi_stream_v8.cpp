// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol v8 Multi-Stream DTOs, Cast nativeDish dedup, defensive 429
// pinBurned parsing, ScreenDecisions v8 helpers, ScreenTelemetry Av1/PyroWave,
// and DeepLink dish://pair-relay + ?slot= parsing.

#include <catch2/catch_test_macros.hpp>

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "core/model/Protocol.h"
#include "core/reducer/DeepLink.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"

#include <QJsonDocument>
#include <QJsonObject>

TEST_CASE("Protocol v8 Multi-Stream and Cast nativeDish DTOs parse cleanly",
          "[protocol][v8][multistream]") {
    const QByteArray displaysJson = R"({
        "virtualDisplayAvailable": true,
        "maxVirtualDisplays": 3,
        "activeVirtualDisplays": 1,
        "displays": [
            {"id": "disp-0", "label": "Primary Monitor", "kind": "physical", "width": 2560, "height": 1440, "refreshHz": 165, "hdr10": true, "primary": true},
            {"id": "vdd-1", "label": "Virtual 1", "kind": "virtual", "width": 1920, "height": 1080, "refreshHz": 120, "hdr10": false, "primary": false}
        ]
    })";
    const auto displays = dish::models::ScreenDisplaysResponseDto::fromJson(
        QJsonDocument::fromJson(displaysJson).object());
    CHECK(displays.virtualDisplayAvailable);
    CHECK(displays.maxVirtualDisplays == 3);
    CHECK(displays.activeVirtualDisplays == 1);
    REQUIRE(displays.displays.size() == 2);
    CHECK(displays.displays[1].kind == QStringLiteral("virtual"));

    const QByteArray streamsJson = R"({
        "isAdmin": true,
        "panicMuteGuests": false,
        "streams": [
            {
                "streamId": "s-1",
                "displayId": "disp-0",
                "displayKind": "physical",
                "appId": "steam:1091500",
                "appName": "Cyberpunk 2077",
                "audioRoute": "client",
                "viewers": [
                    {"deviceId": "dev-a", "deviceName": "Steam Deck", "inputPolicy": "interactive", "role": "admin", "isSelf": true},
                    {"deviceId": "dev-b", "deviceName": "Living Room TV", "inputPolicy": "view_only", "role": "guest", "isSelf": false}
                ]
            }
        ]
    })";
    const auto streams = dish::models::MultiStreamListResponseDto::fromJson(
        QJsonDocument::fromJson(streamsJson).object());
    CHECK(streams.isAdmin);
    CHECK_FALSE(streams.panicMuteGuests);
    REQUIRE(streams.streams.size() == 1);
    REQUIRE(streams.streams[0].viewers.size() == 2);
    CHECK(streams.streams[0].viewers[1].inputPolicy == QStringLiteral("view_only"));

    const QByteArray targetsJson = R"({
        "searching": false,
        "targets": [
            {
                "id": "cast-tv-1",
                "kind": "cast",
                "name": "Living Room TV",
                "model": "Shield TV",
                "capabilityTier": "android-tv",
                "nativeDish": {"deviceId": "dish-tv-1", "name": "Living Room TV", "online": true, "platform": "android-tv"}
            },
            {
                "id": "cast-spk-1",
                "kind": "cast",
                "name": "Kitchen Mini",
                "model": "Nest Mini",
                "capabilityTier": "audio-only"
            }
        ]
    })";
    const auto targets =
        dish::models::CastTargetsDto::fromJson(QJsonDocument::fromJson(targetsJson).object());
    REQUIRE(targets.targets.size() == 2);
    CHECK(targets.targets[0].nativeDish.has_value());
    CHECK(targets.targets[0].nativeDish->online);
    CHECK(targets.targets[0].nativeDish->deviceId == QStringLiteral("dish-tv-1"));
    CHECK(targets.targets[0].capabilityTier == QStringLiteral("android-tv"));
    CHECK_FALSE(targets.targets[0].isAudioOnly());
    CHECK(targets.targets[1].isAudioOnly());
}

TEST_CASE("PairResponse parses defensive 429 pinBurned and retryAfterSec", "[protocol][pairing]") {
    const QByteArray body = R"({
        "ok": false,
        "error": "pinBurned",
        "pinBurned": true,
        "retryAfterSec": 45
    })";
    const auto parsed =
        dish::models::PairResponse::fromJson(QJsonDocument::fromJson(body).object());
    CHECK_FALSE(parsed.ok);
    CHECK(parsed.pinBurned);
    CHECK(parsed.retryAfterSec == 45);
}

TEST_CASE("ScreenDecisions OtherPcTookSoundOrPicture releases both video and audio",
          "[screen][decisions]") {
    using namespace dish::screen;

    const auto delta = screenWriteFor(PlayAct::OtherPcTookSoundOrPicture, ScreenSnapshot{});
    REQUIRE(delta.video.has_value());
    REQUIRE(delta.audio.has_value());
    CHECK(*delta.video == "none");
    CHECK(*delta.audio == "none");

    CHECK(parseScreenCodec("av1") == ScreenCodec::Av1);
    CHECK(parseScreenCodec("pyrowave") == ScreenCodec::PyroWave);
    CHECK(screenCodecName(ScreenCodec::Av1) == "av1");
    CHECK(screenCodecName(ScreenCodec::PyroWave) == "pyrowave");
}

TEST_CASE("DeepLink parses dish://pair-relay and ?slot= query", "[deeplink][reducer]") {
    using namespace dish::reducer;

    const auto relay = parseDeepLink("dish://pair-relay?address=10.0.0.5:9879&pin=1234&name=Desk");
    REQUIRE(relay.has_value());
    CHECK(relay->target == DeepLinkTarget::PairRelay);
    CHECK(relay->address == "10.0.0.5:9879");
    CHECK(relay->pin == "1234");
    CHECK(relay->name == "Desk");

    const auto bindingLink = parseDeepLink("dish://bindings?slot=usb:054c:0ce6:0");
    REQUIRE(bindingLink.has_value());
    CHECK(bindingLink->target == DeepLinkTarget::BindingDetail);
    CHECK(bindingLink->id == "usb:054c:0ce6:0");

    const auto ctrlLink = parseDeepLink("dish://controllers?slot=usb:054c:0ce6:0");
    REQUIRE(ctrlLink.has_value());
    CHECK(ctrlLink->target == DeepLinkTarget::ControllerDetail);
    CHECK(ctrlLink->id == "usb:054c:0ce6:0");

    const auto ipv6Link = parseDeepLink("dish://custom-connection?host=2001:db8::1&port=9879");
    REQUIRE(ipv6Link.has_value());
    CHECK(ipv6Link->target == DeepLinkTarget::CustomConnection);
    CHECK(ipv6Link->address == "[2001:db8::1]:9879");
}
