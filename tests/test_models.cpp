// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Every JSON literal here is a verbatim example from the Protocol-1 contract;
// they are the oracle, so do not "tidy" them.

#include "Models/Models.h"
#include "core/catalog/BundledCatalog.h"
#include "core/model/Protocol.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using namespace dish::models;
namespace proto = dish::proto;

namespace {
QJsonObject parse(const char* json) { return QJsonDocument::fromJson(QByteArray(json)).object(); }
} // namespace

TEST_CASE("DiscoveredServer::id prefers machineId over ip:port", "[models][identity]") {
    DiscoveredServer s;
    s.ip = "192.168.1.42";
    s.udpPort = 9876;
    s.machineId = "abc123";
    // Protocol-1 keys on machineId so a DHCP address change keeps one identity.
    REQUIRE(s.id() == "mid:abc123");
    REQUIRE(s.isValid());
}

TEST_CASE("DiscoveredServer::id falls back to ip:udpPort without machineId", "[models][identity]") {
    DiscoveredServer s;
    s.ip = "192.168.1.42";
    s.udpPort = 9876;
    REQUIRE(s.id() == "wifi:192.168.1.42:9876");
}

TEST_CASE("DiscoveredServer.fromJson reads machineId from beacon or mDNS mid",
          "[models][identity]") {
    const auto beacon = DiscoveredServer::fromJson(parse(R"({"machineId":"m1"})"));
    REQUIRE(beacon.machineId == "m1");
    const auto mdns = DiscoveredServer::fromJson(parse(R"({"mid":"m2"})"));
    REQUIRE(mdns.machineId == "m2");
}

TEST_CASE("DiscoveredServer.fromJson defaults missing ports", "[models]") {
    const auto s = DiscoveredServer::fromJson(parse(R"({"name":"satellite-1"})"));
    REQUIRE(s.name == "satellite-1");
    REQUIRE(s.ip.isEmpty());
    REQUIRE(s.udpPort == kDefaultUdpPort);
    REQUIRE(s.pairPort == kDefaultPairPort);
    REQUIRE(s.httpPort == kDefaultHttpPort);
}

TEST_CASE("PairResponse parses Path-A success {ok, sharedKey}", "[models][pair]") {
    const auto r = PairResponse::fromJson(parse(
        R"({"ok":true,"message":"paired successfully","sharedKey":"deadbeef","protocolVersion":1})"));
    REQUIRE(r.ok);
    REQUIRE(r.reachable);
    REQUIRE(r.sharedKey.has_value());
    REQUIRE(*r.sharedKey == "deadbeef");
    REQUIRE_FALSE(r.pending);
}

TEST_CASE("PairResponse parses Path-B pending {ok:false, pending:true}", "[models][pair]") {
    const auto r = PairResponse::fromJson(
        parse(R"({"ok":false,"pending":true,"message":"awaiting approval on the satellite"})"));
    REQUIRE_FALSE(r.ok);
    REQUIRE(r.pending);
    REQUIRE(r.reachable);
    REQUIRE_FALSE(r.sharedKey.has_value());
}

TEST_CASE("PairResponse parses bad-pin error body", "[models][pair]") {
    const auto r =
        PairResponse::fromJson(parse(R"({"ok":false,"error":"invalid or expired PIN"})"));
    REQUIRE_FALSE(r.ok);
    REQUIRE(r.error.has_value());
    REQUIRE(*r.error == "invalid or expired PIN");
}

TEST_CASE("PairResponse::fromStatusJson parses approved with key", "[models][pair]") {
    const auto r = PairResponse::fromStatusJson(
        parse(R"({"ok":true,"status":"approved","sharedKey":"ab12"})"));
    REQUIRE(r.ok);
    REQUIRE(r.status.has_value());
    REQUIRE(*r.status == "approved");
    REQUIRE(*r.sharedKey == "ab12");
}

TEST_CASE("PairResponse::fromStatusJson parses pending/denied", "[models][pair]") {
    REQUIRE(*PairResponse::fromStatusJson(parse(R"({"ok":false,"status":"pending"})")).status ==
            "pending");
    REQUIRE(*PairResponse::fromStatusJson(parse(R"({"ok":false,"status":"denied"})")).status ==
            "denied");
}

TEST_CASE("PairResponse default-constructed is reachable=false", "[models][pair]") {
    PairResponse r;
    REQUIRE_FALSE(r.reachable);
    REQUIRE(r.httpStatus == 0);
}

TEST_CASE("SessionResponse parses the contract's PUT example", "[models][session]") {
    const auto r = SessionResponse::fromJson(parse(R"({
        "connectionId":"conn_ab12cd34",
        "token":"0007a1b2",
        "sessionSalt":"a1b2c3d4e5f60718",
        "epoch":3,
        "maxControllers":16,
        "protocolVersion":1,
        "controllers":[
          {"ctrlIdx":0,"result":"ok","appliedType":0,
           "motion":{"sinkSupportedForType":true,"backendOk":true}}
        ],
        "hostFeatures":{"mouseControl":{"granted":true}}
    })"));
    REQUIRE(r.connectionId.has_value());
    REQUIRE(*r.connectionId == "conn_ab12cd34");
    REQUIRE(*r.token == "0007a1b2");
    REQUIRE(*r.sessionSalt == "a1b2c3d4e5f60718"); // 16 hex = 8 bytes feeds HKDF
    REQUIRE(r.epoch == 3);
    REQUIRE(r.maxControllers == 16);
    REQUIRE(r.controllers.size() == 1);
    const auto& c = r.controllers.first();
    REQUIRE(c.ctrlIdx == 0);
    REQUIRE(c.result == "ok");
    REQUIRE(c.resultCode == proto::kApplyOk);
    REQUIRE(c.ok());
    REQUIRE(c.slotIsLive());
    REQUIRE(c.appliedType == 0);
    REQUIRE(c.motionSinkSupportedForType);
    REQUIRE(c.motionBackendOk);
    REQUIRE(r.mouseControl.granted);
    REQUIRE_FALSE(r.unauthorized());
}

TEST_CASE("SessionResponse reads the settled protocol version back", "[models][session]") {
    // The echo keys the wire frames, so it has to survive the DTO unchanged.
    const auto r = SessionResponse::fromJson(parse(R"({"protocolVersion":2})"));
    REQUIRE(r.protocolVersion == 2);
}

TEST_CASE("an absent protocolVersion reads as 1, not as ours", "[models][session]") {
    // The contract says an omitted field means 1. Defaulting to this build's
    // version would make a pre-versioning satellite look like it agreed to the
    // 19-byte POINTER frame it cannot decode.
    const auto session = SessionResponse::fromJson(parse(R"({"epoch":1})"));
    CHECK(session.protocolVersion == proto::kProtocolVersionMin);
    CHECK(session.protocolVersion == 1);
    const auto pair = PairResponse::fromJson(parse(R"({"ok":true})"));
    CHECK(pair.protocolVersion == 1);
}

TEST_CASE("the 409 body's version range is parsed on both surfaces", "[models][session][pair]") {
    // `supported` / `supportedMin` are what tell the client which end is behind,
    // and version negotiation happens on pairing as well as the session PUT.
    const auto session = SessionResponse::fromJson(
        parse(R"({"error":"protocol version unsupported","supported":2,"supportedMin":1})"));
    CHECK(session.supportedProtocol == 2);
    CHECK(session.supportedProtocolMin == 1);
    const auto pair = PairResponse::fromJson(
        parse(R"({"ok":false,"error":"protocol version unsupported","supported":3,
                  "supportedMin":2})"));
    CHECK(pair.supportedProtocol == 3);
    CHECK(pair.supportedProtocolMin == 2);
}

TEST_CASE("a body with no version range reads as 0, not as a guess", "[models][session]") {
    // 0 is what the negotiation reducer treats as "the server did not say", and
    // it must not be confused with a real bound.
    const auto r = SessionResponse::fromJson(parse(R"({"error":"nope"})"));
    CHECK(r.supportedProtocol == 0);
    CHECK(r.supportedProtocolMin == 0);
}

TEST_CASE("SessionResponse maps each per-controller result string to its code",
          "[models][session]") {
    auto one = [](const char* result) {
        return SessionResponse::fromJson(
                   parse((std::string(R"({"controllers":[{"ctrlIdx":0,"result":")") + result +
                          R"("}]})")
                             .c_str()))
            .controllers.first();
    };
    REQUIRE(one("ok").resultCode == proto::kApplyOk);
    REQUIRE(one("noSlots").resultCode == proto::kApplyNoSlots);
    REQUIRE(one("pluginFailed").resultCode == proto::kApplyPluginFailed);
    REQUIRE(one("replugFailed").resultCode == proto::kApplyReplugFailed);
    REQUIRE(one("backendUnavailable").resultCode == proto::kApplyBackendUnavailable);
    REQUIRE(one("invalidType").resultCode == proto::kApplyInvalidType);
    REQUIRE(one("invalidIndex").resultCode == proto::kApplyInvalidIndex);
    // replugFailed leaves the previous pad live; every other non-ok result does
    // not.
    REQUIRE(one("replugFailed").slotIsLive());
    REQUIRE_FALSE(one("noSlots").slotIsLive());
    // A result string from a newer server must land on kApplyUnknown.
    REQUIRE(one("somethingNew").resultCode == proto::kApplyUnknown);
    REQUIRE_FALSE(one("somethingNew").slotIsLive());
}

TEST_CASE("SessionResponse flags the terminal 401 body", "[models][session]") {
    const auto notPaired =
        SessionResponse::fromJson(parse(R"({"error":"unauthorized","code":"NOT_PAIRED"})"));
    REQUIRE(notPaired.unauthorized());
    const auto badProof =
        SessionResponse::fromJson(parse(R"({"error":"unauthorized","code":"BAD_PROOF"})"));
    REQUIRE(badProof.unauthorized());
    REQUIRE_FALSE(SessionResponse::fromJson(parse(R"({"error":"boom"})")).unauthorized());
}

TEST_CASE("SessionResponse parses a host-feature denial with reason", "[models][session]") {
    const auto r = SessionResponse::fromJson(
        parse(R"({"hostFeatures":{"mouseControl":{"granted":false,"reason":"notSupported"}}})"));
    REQUIRE_FALSE(r.mouseControl.granted);
    REQUIRE(r.mouseControl.reason.has_value());
    REQUIRE(*r.mouseControl.reason == "notSupported");
}

TEST_CASE("ControllerPutResponse parses {epoch, controller}", "[models][session]") {
    const auto r = ControllerPutResponse::fromJson(parse(R"({
        "epoch":7,
        "controller":{"ctrlIdx":2,"result":"ok","appliedType":1,
                      "motion":{"sinkSupportedForType":true,"backendOk":false}}
    })"));
    REQUIRE(r.epoch == 7);
    REQUIRE(r.controller.has_value());
    REQUIRE(r.controller->ctrlIdx == 2);
    REQUIRE(r.controller->appliedType == 1);
    REQUIRE(r.controller->ok());
    REQUIRE_FALSE(r.unauthorized());
}

TEST_CASE("SessionViewDto parses the contract's GET example", "[models][session]") {
    const auto v = SessionViewDto::fromJson(parse(R"({
        "connectionId":"conn_ab12cd34",
        "deviceId":"dev",
        "epoch":3,
        "protocolVersion":1,
        "maxControllers":16,
        "controllers":[
          {"ctrlIdx":0,"active":true,"appliedType":0,
           "caps":{"rumble":true,"motion":true,"analogTriggers":true,"lightbar":false},
           "touchpadMode":"off",
           "motion":{"sinkSupportedForType":true,"backendOk":true}}
        ],
        "hostFeatures":{"mouseControl":{"granted":true}}
    })"));
    REQUIRE(*v.connectionId == "conn_ab12cd34");
    REQUIRE(v.epoch == 3);
    REQUIRE(v.protocolVersion == 1);
    REQUIRE(v.maxControllers == 16);
    REQUIRE(v.controllers.size() == 1);
    REQUIRE(v.controllers.first().ctrlIdx == 0);
    REQUIRE(v.controllers.first().active);
    REQUIRE(v.controllers.first().appliedType == 0);
    REQUIRE(v.controllers.first().touchpadMode == "off");
    REQUIRE(v.controllers.first().capsPresent);
    REQUIRE(v.controllers.first().caps ==
            (proto::kCapRumble | proto::kCapMotion | proto::kCapAnalogTriggers));
    REQUIRE(v.controllers.first().motionSinkSupportedForType == true);
    REQUIRE(v.controllers.first().motionBackendOk == true);
    REQUIRE(v.mouseControl.granted);
}

TEST_CASE("SessionViewControllerDto without caps/motion blocks reads as not-reported",
          "[models][session]") {
    // An older server omits both blocks; the parse has to distinguish "not
    // told" from "told all-false" or reconcile fights a server that simply
    // predates the fields.
    const auto v = SessionViewDto::fromJson(parse(R"({
        "connectionId":"c","epoch":1,
        "controllers":[{"ctrlIdx":0,"active":true,"appliedType":1}]
    })"));
    REQUIRE_FALSE(v.controllers.first().capsPresent);
    REQUIRE(v.controllers.first().caps == 0);
    REQUIRE_FALSE(v.controllers.first().motionSinkSupportedForType.has_value());
    REQUIRE_FALSE(v.controllers.first().motionBackendOk.has_value());
}

TEST_CASE("CapabilitiesDto parses the contract's capabilities example", "[models][catalog]") {
    const auto c = CapabilitiesDto::fromJson(parse(R"({
        "protocolVersion":1,
        "serverVersion":"1.6.0",
        "maxControllers":16,
        "backend":{"id":"vigem","supported":true,"available":true,"errorCode":null},
        "motion":{"available":true},
        "host":{
          "catalog":{"supported":true},
          "mouseControl":{"supported":true,"available":true},
          "keyboardControl":{"supported":false},
          "rumble":{"supported":true,"available":true}
        }
    })"));
    REQUIRE(c.serverVersion == "1.6.0");
    REQUIRE(c.maxControllers == 16);
    REQUIRE(c.backendId == "vigem");
    REQUIRE(c.hasBackendBlock);
    REQUIRE(c.backendSupported);
    REQUIRE(c.backendAvailable);
    REQUIRE(c.driverAvailable() == std::optional<bool>(true));
    REQUIRE_FALSE(c.backendErrorCode.has_value()); // null → unset
    REQUIRE(c.motionAvailable);
    REQUIRE(c.hasHostBlock);
    REQUIRE(c.hostCatalog.supported);
    REQUIRE(c.hostMouseControl.supported);
    REQUIRE(c.hostMouseControl.available == true);
    REQUIRE_FALSE(c.hostKeyboardControl.supported);
    // keyboardControl carries no `available` key at all.
    REQUIRE_FALSE(c.hostKeyboardControl.available.has_value());
    REQUIRE(c.hostRumble.supported);
}

TEST_CASE("CapabilitiesDto without a host block reads hasHostBlock=false", "[models][catalog]") {
    // Contract: absence means "older server, fall back to the defaults", never
    // "a receiver that can do nothing".
    const auto c = CapabilitiesDto::fromJson(
        parse(R"({"backend":{"id":"vigem","supported":true,"available":true}})"));
    REQUIRE_FALSE(c.hasHostBlock);
    REQUIRE_FALSE(c.hostCatalog.supported);
}

TEST_CASE("CapabilitiesDto surfaces a backend errorCode", "[models][catalog]") {
    const auto c = CapabilitiesDto::fromJson(
        parse(R"({"backend":{"id":"vigem","supported":true,"available":false,
                  "errorCode":"DRIVER_MISSING"},"motion":{"available":false}})"));
    REQUIRE(c.hasBackendBlock);
    REQUIRE_FALSE(c.backendAvailable);
    REQUIRE(c.driverAvailable() == std::optional<bool>(false));
    REQUIRE(c.backendErrorCode.has_value());
    REQUIRE(*c.backendErrorCode == "DRIVER_MISSING");
}

TEST_CASE("CapabilitiesDto distinguishes macOS none stub from legacy satellites omitting backend",
          "[models][catalog]") {
    const auto macStub = CapabilitiesDto::fromJson(
        parse(R"({"backend":{"id":"none","supported":false,"available":false}})"));
    CHECK(macStub.backendId == "none");
    CHECK(macStub.hasBackendBlock);
    CHECK_FALSE(macStub.backendAvailable);
    CHECK(macStub.driverAvailable() == std::optional<bool>(false));

    const auto legacyOmitted =
        CapabilitiesDto::fromJson(parse(R"({"protocolVersion":1,"serverVersion":"1.0.0"})"));
    CHECK(legacyOmitted.backendId.isEmpty());
    CHECK_FALSE(legacyOmitted.hasBackendBlock);
    CHECK_FALSE(legacyOmitted.driverAvailable().has_value());

    const auto legacyEmptyId =
        CapabilitiesDto::fromJson(parse(R"({"backend":{"id":"","available":false}})"));
    CHECK(legacyEmptyId.backendId.isEmpty());
    CHECK_FALSE(legacyEmptyId.hasBackendBlock);
    CHECK_FALSE(legacyEmptyId.driverAvailable().has_value());
}

TEST_CASE("CatalogDto parses controllerTypes + hostFeatures from the contract example",
          "[models][catalog]") {
    const auto c = CatalogDto::fromJson(parse(R"({
        "locale":"en",
        "protocolVersion":1,
        "serverVersion":"1.6.0",
        "controllerTypes":[
          {"id":0,"slug":"xbox360","name":"Xbox 360 Controller","shortName":"Xbox",
           "description":"Best compatibility.",
           "image":{"href":"/api/catalog/images/xbox360","etag":"\"1.6.0\""},
           "features":{"rumble":{"supported":true},"motion":{"supported":false}}},
          {"id":1,"slug":"ds4","name":"DualShock 4","shortName":"PlayStation",
           "description":"PlayStation controller.",
           "image":{"href":"/api/catalog/images/ds4","etag":"\"1.6.0\""},
           "features":{"motion":{"supported":true,"requires":"vigembus>=1.17"},
                       "lightbar":{"supported":true}}}
        ],
        "hostFeatures":{"mouseControl":{"supported":true,"modes":["off","ds4","mouse"]}}
    })"));
    REQUIRE(c.locale == "en");
    REQUIRE(c.serverVersion == "1.6.0");
    // No catalogVersion in this payload → the legacy v1 catalog, per contract.
    REQUIRE(c.catalogVersion == 1);
    REQUIRE(c.controllerTypes.size() == 2);
    REQUIRE(c.controllerTypes[0].id == 0);
    REQUIRE(c.controllerTypes[0].slug == "xbox360");
    REQUIRE(c.controllerTypes[0].name == "Xbox 360 Controller");
    REQUIRE(c.controllerTypes[0].imageHref == "/api/catalog/images/xbox360");
    REQUIRE(c.controllerTypes[0].features.value("motion").supported == false);
    REQUIRE(c.controllerTypes[1].slug == "ds4");
    // `requires` is a structured code, not prose.
    REQUIRE(c.controllerTypes[1].features.value("motion").supported);
    REQUIRE(c.controllerTypes[1].features.value("motion").requires_.has_value());
    REQUIRE(*c.controllerTypes[1].features.value("motion").requires_ == "vigembus>=1.17");
    REQUIRE(c.hostFeatures.value("mouseControl").supported);
    REQUIRE(c.hostFeatures.value("mouseControl").modes == QStringList{"off", "ds4", "mouse"});
}

TEST_CASE("CatalogDto parses catalogVersion, per-type feature modes, and emulates",
          "[models][catalog]") {
    const auto c = CatalogDto::fromJson(parse(R"({
        "locale":"en","protocolVersion":1,"serverVersion":"1.6.0","catalogVersion":2,
        "controllerTypes":[
          {"id":1,"slug":"ds4","name":"DualShock 4","shortName":"PlayStation",
           "description":"PlayStation controller.",
           "features":{"touchpad":{"supported":true,"modes":["ds4"]},
                       "rumble":{"supported":true}},
           "emulates":{"sdlType":"ps4","usb":["054C:05C4","054c:09cc"]}}
        ]
    })"));
    REQUIRE(c.catalogVersion == 2);
    const auto& ds4 = c.controllerTypes.first();
    REQUIRE(ds4.features.value("touchpad").modes == QStringList{"ds4"});
    // Absent modes on a feature is a pre-modes catalog, not an empty offer.
    REQUIRE(ds4.features.value("rumble").modes.isEmpty());
    REQUIRE(ds4.emulates.has_value());
    REQUIRE(ds4.emulates->sdlType == "ps4");
    // usb identities normalize to lowercase — SDL/hidapi report either case.
    REQUIRE(ds4.emulates->usb == QStringList{"054c:05c4", "054c:09cc"});
}

TEST_CASE("CatalogTypeDto without emulates reads as no hint", "[models][catalog]") {
    const auto c = CatalogDto::fromJson(parse(R"({
        "controllerTypes":[{"id":0,"slug":"xbox360","name":"X","features":{}}]
    })"));
    REQUIRE_FALSE(c.controllerTypes.first().emulates.has_value());
}

TEST_CASE("ControllerDescriptor.toJson matches the contract's controllers[] element",
          "[models][descriptor]") {
    ControllerDescriptor d;
    d.ctrlIdx = 0;
    d.type = proto::kControllerTypePlayStation;
    d.caps = proto::kCapRumble | proto::kCapMotion | proto::kCapAnalogTriggers; // no lightbar
    d.touchpadMode = proto::kTouchpadModeDs4;
    const auto obj = d.toJson();
    REQUIRE(obj.value("ctrlIdx").toInt() == 0);
    REQUIRE(obj.value("type").toInt() == 1);
    const auto caps = obj.value("caps").toObject();
    REQUIRE(caps.value("rumble").toBool());
    REQUIRE(caps.value("motion").toBool());
    REQUIRE(caps.value("analogTriggers").toBool());
    REQUIRE_FALSE(caps.value("lightbar").toBool());
    REQUIRE(obj.value("touchpadMode").toString() == "ds4");
}

TEST_CASE("the descriptor carries the protocol 4 extended-buttons claim", "[models][descriptor]") {
    ControllerDescriptor d;
    d.caps = proto::kCapExtendedButtons;
    const auto caps = d.toJson().value("caps").toObject();
    CHECK(caps.value("extendedButtons").toBool());
    CHECK_FALSE(caps.value("hapticAudio").toBool());
    CHECK_FALSE(caps.value("rumble").toBool());
}

TEST_CASE("a controller view reads the extended-buttons claim back off its caps",
          "[models][session]") {
    const auto v = SessionViewDto::fromJson(parse(R"({
        "connectionId":"conn_1","epoch":1,"protocolVersion":4,"maxControllers":16,
        "controllers":[{"ctrlIdx":0,"active":true,"appliedType":0,
           "caps":{"analogTriggers":true,"extendedButtons":true},"touchpadMode":"off"}]
    })"));
    REQUIRE(v.controllers.size() == 1);
    CHECK(v.controllers.first().caps == (proto::kCapAnalogTriggers | proto::kCapExtendedButtons));
}

TEST_CASE("the descriptor carries the protocol-2 actuator caps", "[models][descriptor]") {
    // The satellite gates MSG_TRIGGER_EFFECTS and MSG_PLAYER_LEDS on exactly
    // these two keys, so a missing or misspelled one is a feature that silently
    // never arrives.
    ControllerDescriptor d;
    d.caps = proto::kCapTriggerEffects | proto::kCapPlayerLeds;
    const auto caps = d.toJson().value("caps").toObject();
    CHECK(caps.value("triggerEffects").toBool());
    CHECK(caps.value("playerLeds").toBool());
    CHECK_FALSE(caps.value("rumble").toBool());
    CHECK_FALSE(caps.value("lightbar").toBool());
}

TEST_CASE("the actuator caps round-trip through the caps fold", "[models][descriptor]") {
    // The client re-reads its own descriptor out of the session view to
    // reconcile against, so the fold and its inverse have to agree or every
    // heartbeat would read as drift and re-PUT.
    ControllerDescriptor d;
    d.caps = proto::kCapAnalogTriggers | proto::kCapRumble | proto::kCapMotion |
             proto::kCapLightbar | proto::kCapTriggerEffects | proto::kCapPlayerLeds |
             proto::kCapMic | proto::kCapSpeaker;
    const auto view = SessionViewControllerDto::fromJson(d.toJson());
    CHECK(view.capsPresent);
    CHECK(view.caps == d.caps);
}

TEST_CASE("a server that omits the new caps reads them as absent, not set",
          "[models][descriptor]") {
    // Forward and backward compatibility both live here: an older satellite
    // echoes a caps object without the newer keys, and reading a missing key as
    // true would make the client believe an actuator was negotiated.
    const auto view = SessionViewControllerDto::fromJson(
        parse(R"({"ctrlIdx":0,"caps":{"rumble":true,"motion":false,
                  "analogTriggers":true,"lightbar":false}})"));
    CHECK(view.capsPresent);
    CHECK((view.caps & proto::kCapTriggerEffects) == 0);
    CHECK((view.caps & proto::kCapPlayerLeds) == 0);
    CHECK((view.caps & proto::kCapMic) == 0);
    CHECK((view.caps & proto::kCapSpeaker) == 0);
    CHECK((view.caps & proto::kCapRumble) != 0);
}

TEST_CASE("the descriptor carries the audio caps as the contract's slugs", "[models][descriptor]") {
    // The satellite gates the whole controller-audio feature on exactly these
    // two keys ("mic" gates MSG_MIC_AUDIO in and MSG_MIC_LED out, "speaker"
    // gates MSG_SPEAKER_AUDIO), so a missing or misspelled one is audio that
    // silently never flows.
    ControllerDescriptor d;
    d.caps = proto::kCapMic;
    auto caps = d.toJson().value("caps").toObject();
    CHECK(caps.value("mic").toBool());
    CHECK_FALSE(caps.value("speaker").toBool());
    // Independent directions on the wire too.
    d.caps = proto::kCapSpeaker;
    caps = d.toJson().value("caps").toObject();
    CHECK_FALSE(caps.value("mic").toBool());
    CHECK(caps.value("speaker").toBool());
    // Both keys are ALWAYS present, false when unclaimed, like every other cap.
    d.caps = 0;
    caps = d.toJson().value("caps").toObject();
    REQUIRE(caps.contains("mic"));
    REQUIRE(caps.contains("speaker"));
    CHECK_FALSE(caps.value("mic").toBool());
    CHECK_FALSE(caps.value("speaker").toBool());
}

TEST_CASE("the audio caps parse back from the session view", "[models][descriptor]") {
    const auto view = SessionViewControllerDto::fromJson(
        parse(R"({"ctrlIdx":2,"caps":{"analogTriggers":true,"mic":true,"speaker":false}})"));
    CHECK(view.capsPresent);
    CHECK((view.caps & proto::kCapMic) != 0);
    CHECK((view.caps & proto::kCapSpeaker) == 0);
}

TEST_CASE("the DualSense Edge is catalog type 4, slug dualsenseedge", "[models][catalog]") {
    // Wire constants (satellite docs/contract.md): the id and the slug are protocol
    // vocabulary, never localized.
    CHECK(proto::kControllerTypeDualSenseEdge == 4);
    CHECK(dish::catalog::kSlugDualSenseEdge == "dualsenseedge");
    CHECK(dish::catalog::kFeatureExtendedButtons == "extendedButtons");
}

TEST_CASE("the bundled DualSense Edge is the DualSense with the four paddles",
          "[models][catalog]") {
    namespace cat = dish::catalog;
    const auto edge = cat::typeFeatureSlugs(cat::kSlugDualSenseEdge);
    REQUIRE(edge.has_value());
    const auto dualsense = cat::typeFeatureSlugs(cat::kSlugDualSense);
    REQUIRE(dualsense.has_value());
    auto expected = *dualsense;
    expected.push_back(cat::kFeatureExtendedButtons);
    CHECK(*edge == expected);
    // No other bundled type renders a paddle, and the slug stays out of the
    // protocol-1 vocabulary like the audio and feedback slugs do.
    for (const auto& slug :
         {cat::kSlugXbox360, cat::kSlugDs4, cat::kSlugDualSense, cat::kSlugSwitchPro}) {
        const auto features = cat::typeFeatureSlugs(slug);
        REQUIRE(features.has_value());
        CHECK_FALSE(cat::containsFeatureSlug(*features, cat::kFeatureExtendedButtons));
    }
    CHECK_FALSE(cat::containsFeatureSlug(cat::knownFeatureSlugs(), cat::kFeatureExtendedButtons));
}

TEST_CASE("typeFeatureSlugsById resolves the Edge's id to the Edge, not the Xbox floor",
          "[models][catalog]") {
    namespace cat = dish::catalog;
    CHECK(cat::typeFeatureSlugsById(proto::kControllerTypeDualSenseEdge) ==
          *cat::typeFeatureSlugs(cat::kSlugDualSenseEdge));
    CHECK(cat::containsFeatureSlug(cat::typeFeatureSlugsById(proto::kControllerTypeDualSenseEdge),
                                   cat::kFeatureTouchpad));
    // The id after the Edge is still nobody's and still degrades to the floor.
    CHECK(cat::typeFeatureSlugsById(proto::kControllerTypeDualSenseEdge + 1) ==
          *cat::typeFeatureSlugs(cat::kSlugXbox360));
}

TEST_CASE("the bundled catalog offers audio on the two Sony types only", "[models][catalog]") {
    // The type layer's offline truth: only the composite personas carry real
    // audio endpoints, so xbox360 and switchpro must never gain the slugs by
    // accident. Offering them for the Sony types cannot outrun the host, which
    // gates audio on its own runtime switch.
    namespace cat = dish::catalog;
    for (const auto& slug : {cat::kSlugDs4, cat::kSlugDualSense}) {
        const auto features = cat::typeFeatureSlugs(slug);
        REQUIRE(features.has_value());
        CHECK(cat::containsFeatureSlug(*features, cat::kFeatureMic));
        CHECK(cat::containsFeatureSlug(*features, cat::kFeatureSpeaker));
    }
    for (const auto& slug : {cat::kSlugXbox360, cat::kSlugSwitchPro}) {
        const auto features = cat::typeFeatureSlugs(slug);
        REQUIRE(features.has_value());
        CHECK_FALSE(cat::containsFeatureSlug(*features, cat::kFeatureMic));
        CHECK_FALSE(cat::containsFeatureSlug(*features, cat::kFeatureSpeaker));
    }
    // And the audio slugs stay OUT of the protocol-1 vocabulary: they ride a
    // whitelist of their own, the trigger-effects precedent audio follows.
    CHECK_FALSE(cat::containsFeatureSlug(cat::knownFeatureSlugs(), cat::kFeatureMic));
    CHECK_FALSE(cat::containsFeatureSlug(cat::knownFeatureSlugs(), cat::kFeatureSpeaker));
    CHECK(cat::audioFeatureSlugs() == std::vector<std::string_view>{cat::kFeatureMic,
                                                                    cat::kFeatureSpeaker,
                                                                    cat::kFeatureHapticAudio});
    // Protocol 3: the haptic lanes ride the DualSense's endpoint alone; the
    // DualShock 4 v2 function is headset-only.
    CHECK(cat::containsFeatureSlug(*cat::typeFeatureSlugs(cat::kSlugDualSense),
                                   cat::kFeatureHapticAudio));
    CHECK_FALSE(
        cat::containsFeatureSlug(*cat::typeFeatureSlugs(cat::kSlugDs4), cat::kFeatureHapticAudio));
    CHECK_FALSE(cat::containsFeatureSlug(cat::knownFeatureSlugs(), cat::kFeatureHapticAudio));
}

TEST_CASE("controllersJson builds the WHOLE desired array", "[models][descriptor]") {
    ControllerDescriptor a;
    a.ctrlIdx = 0;
    a.touchpadMode = proto::kTouchpadModeOff;
    ControllerDescriptor b;
    b.ctrlIdx = 1;
    b.type = proto::kControllerTypePlayStation;
    b.touchpadMode = proto::kTouchpadModeMouse;
    const auto arr = controllersJson({a, b});
    REQUIRE(arr.size() == 2);
    REQUIRE(arr[0].toObject().value("ctrlIdx").toInt() == 0);
    REQUIRE(arr[0].toObject().value("touchpadMode").toString() == "off");
    REQUIRE(arr[1].toObject().value("ctrlIdx").toInt() == 1);
    REQUIRE(arr[1].toObject().value("touchpadMode").toString() == "mouse");
}

TEST_CASE("RememberedWifi round-trips through JSON list with machineId", "[models]") {
    RememberedWifi r;
    r.id = "mid:abc";
    r.name = "home";
    r.ip = "1.2.3.4";
    r.hostname = "gaming-pc.ts.net";
    r.machineId = "abc";
    const auto back = rememberedListFromJson(rememberedListToJson({r}));
    REQUIRE(back.size() == 1);
    REQUIRE(back.first().id == r.id);
    REQUIRE(back.first().ip == r.ip);
    REQUIRE(back.first().hostname == "gaming-pc.ts.net");
    REQUIRE(back.first().machineId == "abc");
    REQUIRE(back.first().udpPort == kDefaultUdpPort);
    CHECK(back.first().toDiscovered().hostname == "gaming-pc.ts.net");
}

TEST_CASE("RememberedWifi::fromJson stays backward-compatible with legacy entries lacking hostname",
          "[models]") {
    const auto legacy = RememberedWifi::fromJson(parse(
        R"({"id":"wifi:192.168.1.42:9876","name":"PC","ip":"192.168.1.42","udpPort":9876,"pairPort":9443,"httpPort":9443,"machineId":""})"));
    CHECK(legacy.id == "wifi:192.168.1.42:9876");
    CHECK(legacy.ip == "192.168.1.42");
    CHECK(legacy.hostname.isEmpty());
    CHECK(legacy.toDiscovered().id() == "wifi:192.168.1.42:9876");
}

TEST_CASE("DiscoveredServer::id uses normalized hostname when machineId is absent",
          "[models][identity]") {
    DiscoveredServer s;
    s.ip = "100.80.1.2";
    s.hostname = "Gaming-PC.ts.net";
    s.udpPort = 9900;
    CHECK(s.id() == "wifi:gaming-pc.ts.net:9900");

    // Changing resolved IP does not change identity while hostname is preserved.
    s.ip = "100.80.1.99";
    CHECK(s.id() == "wifi:gaming-pc.ts.net:9900");

    // machineId still outranks hostname when present.
    s.machineId = "m1";
    CHECK(s.id() == "mid:m1");
}
