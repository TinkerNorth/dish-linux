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
#include "source/net/DeepLinkCodec.h"

#include <QJsonDocument>
#include <QJsonObject>

TEST_CASE("Protocol v8 Multi-Stream and Cast nativeDish DTOs match live Satellite wire JSON",
          "[protocol][v8][multistream]") {
    // Live GET /api/screen/displays response (satellite screen_json.cpp:displaysResponseJson).
    const QByteArray displaysJson = R"({
        "epoch": 7,
        "maxVirtualDisplays": 3,
        "activeVirtualDisplays": 1,
        "virtualDisplayDriver": {
            "id": "vdd",
            "installed": true,
            "maxRefreshHz": 240
        },
        "displays": [
            {"id": "disp-0", "label": "Primary Monitor", "kind": "physical", "width": 2560, "height": 1440, "refreshHz": 165, "hdr10": true, "primary": true, "attachCount": 1},
            {"id": "vdd-1", "label": "Virtual 1", "kind": "virtual", "width": 1920, "height": 1080, "refreshHz": 120, "hdr10": false, "primary": false, "attachCount": 0}
        ]
    })";
    const auto displays = dish::models::ScreenDisplaysResponseDto::fromJson(
        QJsonDocument::fromJson(displaysJson).object());
    CHECK(displays.virtualDisplayAvailable);
    CHECK(displays.maxVirtualDisplays == 3);
    CHECK(displays.activeVirtualDisplays == 1);
    REQUIRE(displays.displays.size() == 2);
    CHECK(displays.displays[0].inUse);
    CHECK(displays.displays[0].attachCount == 1);
    CHECK_FALSE(displays.displays[1].inUse);
    CHECK(displays.displays[1].kind == QStringLiteral("virtual"));

    // Live GET /api/screen response with nested multiStream object.
    const QByteArray screenJson = R"({
        "epoch": 12,
        "protocolVersion": 8,
        "apps": [],
        "video": {"on": "other"},
        "audio": {"on": "other", "route": "picture"},
        "multiStream": {
            "maxStreams": 4,
            "maxCastLanes": 2,
            "maxVirtualDisplays": 3,
            "activeVirtualDisplays": 1,
            "panicMutedGuests": true,
            "streams": [
                {
                    "streamId": 42,
                    "transport": "native",
                    "state": "live",
                    "ownerRole": "admin",
                    "deviceId": "dev-a",
                    "deviceName": "Steam Deck",
                    "displaySourceId": "disp-0",
                    "displayKind": "physical",
                    "hasVideo": true,
                    "hasAudio": true,
                    "inputPolicy": "view_only",
                    "audioRoute": "with_stream",
                    "audioChannels": 2
                }
            ],
            "displays": [
                {"id": "disp-0", "label": "Primary Monitor", "kind": "physical", "width": 2560, "height": 1440, "refreshHz": 165, "hdr10": true, "primary": true, "attachCount": 1}
            ]
        }
    })";
    const auto screenState =
        dish::models::ScreenStateDto::fromJson(QJsonDocument::fromJson(screenJson).object());
    REQUIRE(screenState.multiStream.has_value());
    CHECK(screenState.multiStream->isAdmin);
    CHECK(screenState.multiStream->panicMuteGuests);
    CHECK(screenState.multiStream->maxStreams == 4);
    REQUIRE(screenState.multiStream->streams.size() == 1);
    CHECK(screenState.multiStream->streams[0].streamId == QStringLiteral("42"));
    CHECK(screenState.multiStream->streams[0].streamIdNum == 42U);
    CHECK(screenState.multiStream->streams[0].displayId == QStringLiteral("disp-0"));
    CHECK(screenState.multiStream->streams[0].ownerDeviceId == QStringLiteral("dev-a"));
    CHECK(screenState.multiStream->streams[0].ownerDeviceName == QStringLiteral("Steam Deck"));
    CHECK(screenState.multiStream->streams[0].inputPolicy == QStringLiteral("view_only"));

    // Live POST /api/screen/streams (201) response with top-level port/salt/viewerTag.
    const QByteArray createdJson = R"({
        "ok": true,
        "stream": {
            "streamId": 43,
            "transport": "native",
            "state": "live",
            "ownerRole": "admin",
            "deviceId": "dev-self",
            "deviceName": "Linux Desktop",
            "displaySourceId": "vdd-1",
            "displayKind": "virtual",
            "hasVideo": true,
            "hasAudio": true,
            "inputPolicy": "interactive",
            "audioRoute": "with_stream",
            "audioChannels": 6,
            "video": {"codec": "hevc", "width": 1920, "height": 1080, "fps": 120}
        },
        "port": 9880,
        "salt": "0123456789abcdef0123456789abcdef",
        "viewerTag": "fedcba9876543210"
    })";
    const auto created = dish::models::MultiStreamResponseDto::fromJson(
        QJsonDocument::fromJson(createdJson).object());
    REQUIRE(created.stream.has_value());
    CHECK(created.stream->streamId == QStringLiteral("43"));
    CHECK(created.stream->displayId == QStringLiteral("vdd-1"));
    REQUIRE(created.stream->media.has_value());
    CHECK(created.stream->media->id == 43U);
    CHECK(created.stream->media->port == 9880);
    CHECK(created.stream->media->salt == QStringLiteral("0123456789abcdef0123456789abcdef"));
    CHECK(created.stream->media->viewerTag == QStringLiteral("fedcba9876543210"));
    REQUIRE(created.stream->media->video.has_value());
    CHECK(created.stream->media->video->fps == 120);
    REQUIRE(created.stream->media->audio.has_value());
    CHECK(created.stream->media->audio->channels == 6);

    // Live POST /api/screen/streams, PATCH /api/screen/streams/:id, POST /api/screen/overlay.
    dish::models::MultiStreamCreateRequest createReq;
    createReq.displayMode = QStringLiteral("attach");
    createReq.displayId = QStringLiteral("disp-0");
    createReq.audioRoute = QStringLiteral("picture");
    createReq.takeOver = true;
    const QJsonObject createObj = createReq.toJson();
    CHECK(
        createObj.value(QStringLiteral("displaySource")).toObject().value(QStringLiteral("mode")) ==
        QStringLiteral("attach"));
    CHECK(createObj.value(QStringLiteral("displaySource"))
              .toObject()
              .value(QStringLiteral("displayId")) == QStringLiteral("disp-0"));
    CHECK(createObj.value(QStringLiteral("audio")).toObject().value(QStringLiteral("route")) ==
          QStringLiteral("with_stream"));
    CHECK(createObj.value(QStringLiteral("takeOver")).toBool());

    dish::models::MultiStreamPatchRequest patchReq;
    patchReq.displayMode = QStringLiteral("none");
    patchReq.audioRoute = QStringLiteral("self");
    const QJsonObject patchObj = patchReq.toJson();
    CHECK(
        patchObj.value(QStringLiteral("displaySource")).toObject().value(QStringLiteral("mode")) ==
        QStringLiteral("none"));
    CHECK(patchObj.value(QStringLiteral("audio")).toObject().value(QStringLiteral("route")) ==
          QStringLiteral("device_only"));

    const QJsonObject overlayObj =
        dish::models::CastOverlayRequest{QStringLiteral("always")}.toJson();
    CHECK(overlayObj.value(QStringLiteral("overlay")).toString() == QStringLiteral("pinned"));

    // Live GET /api/screen/targets including castBlocked and nativeDish.
    const QByteArray targetsJson = R"({
        "searching": false,
        "castBlocked": true,
        "targets": [
            {
                "id": "cast:tv-1",
                "kind": "cast",
                "name": "Living Room TV",
                "model": "Shield TV",
                "capabilityTier": "android-tv",
                "nativeDish": {"deviceId": "dish-tv-1", "name": "Living Room TV", "online": true, "platform": "android-tv"}
            },
            {
                "id": "cast:spk-1",
                "kind": "cast",
                "name": "Kitchen Mini",
                "model": "Nest Mini",
                "capabilityTier": "audio-only",
                "nativeDish": null
            }
        ]
    })";
    const auto targets =
        dish::models::CastTargetsDto::fromJson(QJsonDocument::fromJson(targetsJson).object());
    CHECK(targets.castBlocked);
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
    using dish::net::parseDeepLink;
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
