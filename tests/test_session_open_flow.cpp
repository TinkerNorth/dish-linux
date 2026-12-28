// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The connect PUT, driven through the real WifiConnectionManager against a
// satellite on loopback: a grant takes the connection live, a grant this end
// cannot carry is handed back, and each refusal takes its own way out, the
// silent retry it may arm included.
//
// test_session_manager.cpp pins the pure verdicts that choose between these
// arms. This pins what the manager does on each one.

#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/model/Protocol.h"
#include "core/net/Tofu.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/Reconcile.h"

#include "FakePairingListener.h"
#include "ManagerRig.h"
#include "ServerPacket.h"
#include "satellite_client_test_access.h"
#include "wifi_connection_test_access.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

using dish::net::ConnectIntent;
using dish::net::SessionState;
using dish::net::WifiConnection;
using dish::net::WifiConnectionManager;
using dish::reducer::ProtocolCompat;
using dish::test::ManagerRig;
using dish::test::PairingAnswer;
using dish::test::SeenRequest;
using dish::test::settle;
using dish::test::spinFor;

namespace {

const QString kSessionPath = QStringLiteral("/api/connections");
// The session grantingEverything hands out, where its release is addressed.
const QString kGrantedSessionPath = QStringLiteral("/api/connections/c-1");
const QString kCapabilitiesPath = QStringLiteral("/api/server/capabilities");
// The one slot the audio case attaches, at the first controller index.
const QString kSlot = QStringLiteral("sdl:1");
const QString kSlotControllerPath = QStringLiteral("/api/connections/c-1/controllers/0");
// Past the first silent retry's backoff (reducer::backoffDelayMs(1), one second), with room.
constexpr int kPastFirstRetryMs = 2500;
// Long enough for a request the manager should not have sent to reach the listener.
constexpr int kNothingFollowsMs = 500;
// A UDP port the controller socket refuses, where the REST port is fine.
constexpr int kUnusableUdpPort = 0;
// Public, and reserved for documentation (RFC 5737), so a guard that let it through dials no one.
const QString kPublicIp = QStringLiteral("203.0.113.5");
const std::vector<QString> kOnlyUnreachable{QStringLiteral("unreachable")};

// Every session PUT is answered with `status` and `body`; anything else is granted.
std::function<PairingAnswer(const SeenRequest&)> answeringSessions(int status, QJsonObject body) {
    return [status, body](const SeenRequest& r) {
        if (r.path == kSessionPath) { return PairingAnswer{status, body}; }
        return dish::test::grantingEverything(r);
    };
}

bool isSlotPut(const SeenRequest& request) {
    return request.method == "PUT" && request.path == kSlotControllerPath;
}

PairingAnswer slotResult(const QString& result, const int epoch = 2) {
    const QJsonObject controller{{QStringLiteral("ctrlIdx"), 0},
                                 {QStringLiteral("result"), result},
                                 {QStringLiteral("appliedType"), 0}};
    return {200, QJsonObject{{QStringLiteral("epoch"), epoch},
                             {QStringLiteral("controller"), controller}}};
}

// A satellite whose probe grants the controller speaker and nothing else; everything else is
// granted as grantingEverything grants it.
PairingAnswer grantingTheSpeaker(const SeenRequest& r) {
    if (isSlotPut(r)) { return slotResult(QStringLiteral("ok")); }
    if (r.path == kCapabilitiesPath) {
        const QJsonObject controllerAudio{{QStringLiteral("enabled"), true},
                                          {QStringLiteral("mic"), false},
                                          {QStringLiteral("speaker"), true},
                                          {QStringLiteral("hapticAudio"), false}};
        return PairingAnswer{200,
                             QJsonObject{{QStringLiteral("controllerAudio"), controllerAudio}}};
    }
    return dish::test::grantingEverything(r);
}

// With a key on file, a connect goes straight to the session PUT.
void keyed(ManagerRig& rig) {
    rig.store->setSharedKey(dish::test::kFixtureSharedKey, rig.server.id());
}

WifiConnection* connection(const ManagerRig& rig) { return rig.wifi->get(rig.server.id()); }

bool inState(const ManagerRig& rig, SessionState state) {
    const auto* conn = connection(rig);
    return conn != nullptr && conn->state() == state;
}

// A satellite the user connected to, now live and remembered.
void liveByUser(ManagerRig& rig) {
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
}

// The per-controller PUTs the slot drew, in order.
std::vector<SeenRequest> slotPuts(const ManagerRig& rig) {
    std::vector<SeenRequest> puts;
    for (const auto& r : rig.listener.requests()) {
        const bool isTheSlot = r.path == kSlotControllerPath;
        const bool isAPut = r.method == "PUT";
        if (isTheSlot && isAPut) { puts.push_back(r); }
    }
    return puts;
}

bool claimsTheSpeaker(const SeenRequest& put) {
    return put.body.value(QStringLiteral("caps"))
        .toObject()
        .value(QStringLiteral("speaker"))
        .toBool();
}

// What AppModel does with a moved grant, reduced to one slot: re-fold the descriptor with the
// grant's word on the speaker. The manager converges the rest on the controller's own route.
void refoldSpeakerCap(WifiConnection& conn) {
    conn.attachSlot(kSlot, dish::proto::kControllerTypeDualSense, /*hasLightbar=*/false,
                    /*hasMotion=*/false, /*hasRumble=*/false, dish::proto::kTouchpadModeOff,
                    /*hasTriggerEffects=*/false, /*hasPlayerLeds=*/false, /*hasMic=*/false,
                    /*hasSpeaker=*/conn.hostSpeakerAvailable());
}

// How many times the granted session was handed back to the satellite.
int releasesOfTheGrant(const ManagerRig& rig) {
    int n = 0;
    for (const auto& r : rig.listener.requests()) {
        const bool isTheGrant = r.path == kGrantedSessionPath;
        const bool isARelease = r.method == "DELETE";
        if (isTheGrant && isARelease) { ++n; }
    }
    return n;
}

// What an older install of the satellite presented, pinned for its address.
const QString kOlderFingerprint = QString(64, QLatin1Char('0'));

void pinAnOlderCertificate(ManagerRig& rig) {
    rig.store->facade().pins().pin(rig.server.ip, kOlderFingerprint);
}

QString pinnedFor(const ManagerRig& rig) {
    return rig.store->facade().pins().pinnedFingerprint(rig.server.ip).value_or(QString());
}

QString fingerprintOf(const QByteArray& certDer) {
    return QString::fromStdString(
        dish::net::sha256FingerprintHex(reinterpret_cast<const std::uint8_t*>(certDer.constData()),
                                        static_cast<std::size_t>(certDer.size())));
}

} // namespace

TEST_CASE("session open: a grant goes live on the satellite's connection id, and is remembered",
          "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    const auto* conn = connection(rig);
    CHECK(conn->connectionId() == QStringLiteral("c-1"));
    CHECK(conn->client() != nullptr);
    CHECK(conn->settledProtocolVersion() == dish::proto::kProtocolVersion);
    CHECK(conn->protocolCompat() == ProtocolCompat::Current);
    CHECK(rig.remembered());
    CHECK(rig.errors() == 0);

    const auto& put = rig.listener.requests().front();
    CHECK(put.method == "PUT");
    CHECK(put.path == kSessionPath);
    CHECK(put.body.value(QStringLiteral("deviceId")).toString() ==
          rig.store->getOrCreateDeviceId());
    CHECK(put.body.value(QStringLiteral("protocolVersion")).toInt() ==
          dish::proto::kProtocolVersion);
    CHECK_FALSE(put.body.value(QStringLiteral("hmacProof")).toString().isEmpty());
    // A fresh session reads the host's audio verdict again.
    CHECK(spinFor(
        [&] { return rig.listener.seen(QStringLiteral("/api/server/capabilities")) >= 1; }));
}

TEST_CASE("session open: a probe that grants the speaker re-sends the slot with CAP_SPEAKER",
          "[wifi][session][audio]") {
    // The audio caps are promises the probe gates: a slot bound before the probe answers goes to
    // the satellite without the speaker, and the grant, when it lands, re-sends the controller on
    // its own route with the cap. The fold that reads the grant is AppModel's; refoldSpeakerCap
    // stands in for it on the manager's relay of the move.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = grantingTheSpeaker;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    WifiConnection* conn = connection(rig);
    REQUIRE(conn != nullptr);
    refoldSpeakerCap(*conn);
    QObject::connect(rig.wifi.get(), &WifiConnectionManager::hostControllerAudioChanged,
                     rig.wifi.get(), [conn](const QString&) { refoldSpeakerCap(*conn); });

    REQUIRE(spinFor([&] { return slotPuts(rig).size() >= 2; }));
    REQUIRE(spinFor([&] { return conn->slotApplyResult(kSlot) == dish::proto::kApplyOk; }));
    const std::vector<SeenRequest> puts = slotPuts(rig);
    // Before the grant: the slot the late-slot converge sent, without the cap.
    CHECK_FALSE(claimsTheSpeaker(puts.front()));
    // After it: the same controller, re-sent with the cap the grant allows.
    CHECK(claimsTheSpeaker(puts.back()));
    CHECK(conn->hostSpeakerAvailable());
    CHECK_FALSE(conn->hostMicAvailable());
    CHECK(rig.errors() == 0);
}

TEST_CASE("session open: material that does not decode never goes live, and is handed back",
          "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = answeringSessions(
        200, QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("c-1")},
                         {QStringLiteral("token"), QStringLiteral("zz")},
                         {QStringLiteral("sessionSalt"), QStringLiteral("0102030405060708")}});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    REQUIRE(spinFor([&] { return releasesOfTheGrant(rig) == 1; }));

    CHECK(inState(rig, SessionState::Idle));
    CHECK(connection(rig)->client() == nullptr);
    CHECK_FALSE(rig.remembered());
    // The user asked, so the user hears that the link would not come up.
    CHECK(rig.errors() == 1);
}

TEST_CASE("session open: a Protocol 7 grant carrying a 32-byte salt goes live", "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = answeringSessions(
        200, QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("c-1")},
                         {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                         {QStringLiteral("sessionSalt"),
                          QStringLiteral(
                              "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf")},
                         {QStringLiteral("epoch"), 1},
                         {QStringLiteral("protocolVersion"), dish::proto::kProtocolVersion}});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    CHECK(connection(rig)->client() != nullptr);
    CHECK(releasesOfTheGrant(rig) == 0);
    CHECK(rig.errors() == 0);
}

TEST_CASE("session open: a grant whose controller socket will not open is handed back, and a "
          "user tap hears why",
          "[wifi][session]") {
    ManagerRig rig;
    rig.server.udpPort = kUnusableUdpPort;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    REQUIRE(spinFor([&] { return releasesOfTheGrant(rig) == 1; }));

    CHECK(inState(rig, SessionState::Idle));
    CHECK(connection(rig)->client() == nullptr);
    CHECK_FALSE(rig.remembered());
    CHECK(rig.errors() == 1);
}

TEST_CASE("session open: a silent grant whose socket will not open is handed back, without a "
          "word or a retry",
          "[wifi][session]") {
    ManagerRig rig;
    rig.server.udpPort = kUnusableUdpPort;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    REQUIRE(spinFor([&] { return releasesOfTheGrant(rig) == 1; }));
    // A retry would be granted the same session and fail the same way.
    settle(kPastFirstRetryMs);

    CHECK(rig.listener.seen(kSessionPath) == 1);
    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.errors() == 0);
}

TEST_CASE("session open: a 401 drops the key and parks the connection", "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond =
        answeringSessions(401, QJsonObject{{QStringLiteral("code"), QStringLiteral("BAD_PROOF")}});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return !rig.store->sharedKey(rig.server.id()).has_value(); }));

    CHECK(inState(rig, SessionState::Stale));
    // The user asked, so the user hears: pair again.
    CHECK(rig.errors() == 1);
}

TEST_CASE("session open: a 409 that still overlaps is offered again at the satellite's ceiling",
          "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const int ceiling = dish::proto::kProtocolVersion - 1;
    REQUIRE(ceiling >= dish::proto::kProtocolVersionMin);
    rig.listener.respond = answeringSessions(
        409, QJsonObject{{QStringLiteral("supported"), ceiling},
                         {QStringLiteral("supportedMin"), dish::proto::kProtocolVersionMin}});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Stale); }));
    CHECK(connection(rig)->offeredProtocolVersion() == ceiling);

    // The lowered offer sticks to the connection, so the next attempt does not repeat the number
    // that was just refused.
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
    CHECK(rig.listener.requests().back().body.value(QStringLiteral("protocolVersion")).toInt() ==
          ceiling);
}

TEST_CASE("session open: a 409 with no overlap says which end must update", "[wifi][session]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const int newer = dish::proto::kProtocolVersion + 1;
    rig.listener.respond =
        answeringSessions(409, QJsonObject{{QStringLiteral("supported"), newer + 1},
                                           {QStringLiteral("supportedMin"), newer}});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        const auto* conn = connection(rig);
        return conn != nullptr && conn->protocolCompat() == ProtocolCompat::DishUpdateRequired;
    }));

    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.errors() == 1);
    // Terminal: the key is fine, the versions are not.
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
}

TEST_CASE("session open: a changed certificate stops before the proof is sent, key kept",
          "[wifi][session]") {
    // The pin guards the old certificate, so no retry can succeed and only a Forget clears it.
    // Unlike a 401, nothing says the key is bad, so it stays, and so does the pin: with a key
    // behind it, the pin is what keeps the proof from a machine that is not the one that paired.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    pinAnOlderCertificate(rig);
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.errors() == 1; }));

    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.listener.seen(kSessionPath) == 0);
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
    CHECK(pinnedFor(rig) == kOlderFingerprint);
}

TEST_CASE("session open: a satellite pinned before it ever paired, then reinstalled, pairs again",
          "[wifi][session][identity]") {
    // A pin with no pairing behind it was set by a handshake that never led to a key, typically an
    // approval request the operator never answered, and protects nothing: the new certificate is
    // trusted as a first use, in the old one's place.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    pinAnOlderCertificate(rig);
    rig.listener.respond = dish::test::grantingEverything;

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(rig.server.id()); }));

    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
    CHECK(pinnedFor(rig) == fingerprintOf(rig.listener.certDer()));
    CHECK(rig.errors() == 0);
}

TEST_CASE("session open: a silent reconnect to a dead port parks and says nothing",
          "[wifi][session]") {
    ManagerRig rig;
    rig.server.httpPort = dish::test::closedLoopbackPort();
    REQUIRE(rig.server.httpPort != 0);
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Stale); }));

    CHECK(rig.errors() == 0);
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
}

TEST_CASE("session retry: a disconnect cancels a silent retry still waiting out its backoff",
          "[wifi][session][retry]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = answeringSessions(503, QJsonObject{});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Stale); }));
    rig.wifi->disconnect(rig.server.id());
    settle(kPastFirstRetryMs);

    CHECK(rig.listener.seen(kSessionPath) == 1);
    CHECK(inState(rig, SessionState::Idle));
}

TEST_CASE("session retry: a silent failure after the disconnect still retries",
          "[wifi][session][retry]") {
    // The cancel is for the retries the disconnect ended, not for every later one: this is also
    // the order a session death takes, a disconnect and then its own retry.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = answeringSessions(503, QJsonObject{});
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Stale); }));
    rig.wifi->disconnect(rig.server.id());
    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor(
        [&] { return rig.listener.seen(kSessionPath) == 2 && inState(rig, SessionState::Stale); }));

    CHECK(spinFor([&] { return rig.listener.seen(kSessionPath) == 3; }));
}

TEST_CASE("connect guard: an IPv6 satellite is refused before any request, and a user tap hears "
          "why",
          "[wifi][session][ipv6]") {
    // The satellite binds IPv4 only, for REST, the controller link and discovery alike, so an
    // IPv6 address could never reach it. The listener here answers on IPv6 loopback all the same.
    ManagerRig rig(QHostAddress::LocalHostIPv6);
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    settle(kNothingFollowsMs);

    CHECK(rig.listener.requests().empty());
    CHECK(rig.errors() == 1);
    CHECK(connection(rig) == nullptr);
}

TEST_CASE("connect guard: a silent reconnect to an IPv6 satellite is refused without a word",
          "[wifi][session][ipv6]") {
    ManagerRig rig(QHostAddress::LocalHostIPv6);
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    settle(kNothingFollowsMs);

    CHECK(rig.listener.requests().empty());
    CHECK(rig.errors() == 0);
}

TEST_CASE("pairing guard: a PIN pair to an IPv6 satellite is refused before the PIN is sent, and "
          "the sheet hears it is unreachable",
          "[wifi][pairing][ipv6]") {
    ManagerRig rig(QHostAddress::LocalHostIPv6);
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    settle(kNothingFollowsMs);

    CHECK(rig.listener.requests().empty());
    CHECK(rig.errors() == 1);
    CHECK(rig.pairingFailures == kOnlyUnreachable);
    CHECK_FALSE(rig.wifi->isPairingInFlight(rig.server.id()));
}

TEST_CASE("pairing guard: a reverse pair to an IPv6 satellite is refused before a PIN is shown",
          "[wifi][pairing][ipv6]") {
    ManagerRig rig(QHostAddress::LocalHostIPv6);
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    rig.wifi->requestReversePairing(rig.server);
    settle(kNothingFollowsMs);

    CHECK(rig.listener.requests().empty());
    CHECK(rig.errors() == 1);
    CHECK(rig.wifi->reversePairingPhase() == dish::net::ReversePairingPhase::Idle);
}

TEST_CASE("user disconnect: auto-reconnect leaves a satellite the user disconnected alone",
          "[wifi][session][hold]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    liveByUser(rig);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    REQUIRE(rig.remembered());

    rig.wifi->disconnectByUser(rig.server.id());
    // The periodic sweep and every discovery scan both land here.
    rig.wifi->autoReconnectAll();
    settle(kNothingFollowsMs);

    CHECK(rig.listener.seen(kSessionPath) == 1);
    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.wifi->isHeldByUser(rig.server.id()));
}

TEST_CASE("user disconnect: a satellite dropped for any other reason still auto-reconnects",
          "[wifi][session][hold]") {
    // The plain disconnect is what a session death and a suspend take.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    liveByUser(rig);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    rig.wifi->disconnect(rig.server.id());
    rig.wifi->autoReconnectAll();

    CHECK(spinFor(
        [&] { return rig.listener.seen(kSessionPath) == 2 && inState(rig, SessionState::Live); }));
    CHECK_FALSE(rig.wifi->isHeldByUser(rig.server.id()));
}

TEST_CASE("user disconnect: the user's next connect lifts the hold", "[wifi][session][hold]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    liveByUser(rig);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    rig.wifi->disconnectByUser(rig.server.id());

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    CHECK_FALSE(rig.wifi->isHeldByUser(rig.server.id()));

    // Back to ordinary: a drop the user did not ask for is reconnected again.
    rig.wifi->disconnect(rig.server.id());
    rig.wifi->autoReconnectAll();
    CHECK(spinFor([&] { return rig.listener.seen(kSessionPath) == 3; }));
}

TEST_CASE("user disconnect: pairing again lifts the hold", "[wifi][session][hold]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    liveByUser(rig);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    rig.wifi->disconnectByUser(rig.server.id());

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    CHECK_FALSE(rig.wifi->isHeldByUser(rig.server.id()));
}

TEST_CASE("user disconnect: a grant that lands after the Disconnect is handed back, not adopted",
          "[wifi][session][hold]") {
    // The Disconnect ended the attempt the PUT was part of; a session started on its grant would
    // bring back what the user just ended, and a grant nobody uses holds the satellite's slot until
    // its own timeout.
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    keyed(rig);
    rig.listener.hold();

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    rig.wifi->disconnectByUser(rig.server.id());
    rig.listener.release();

    CHECK(spinFor([&] { return releasesOfTheGrant(rig) == 1; }));
    CHECK(inState(rig, SessionState::Idle));
    CHECK_FALSE(rig.remembered());
    CHECK(rig.errors() == 0);
}

TEST_CASE("user disconnect: a refusal that lands after the Disconnect leaves the row as the user "
          "left it",
          "[wifi][session][hold]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = answeringSessions(503, QJsonObject{});
    keyed(rig);
    rig.listener.hold();

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    rig.wifi->disconnectByUser(rig.server.id());
    rig.listener.release();
    settle(kNothingFollowsMs);

    // Not parked as Stale on the backoff curve: the user left it Idle.
    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.errors() == 0);
}

TEST_CASE("user disconnect: forget lifts the hold", "[wifi][session][hold]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    liveByUser(rig);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    rig.wifi->disconnectByUser(rig.server.id());

    rig.wifi->forget(rig.server.id());
    CHECK_FALSE(rig.wifi->isHeldByUser(rig.server.id()));

    // The same satellite remembered again reconnects on its own like any other.
    keyed(rig);
    rig.store->remember(rig.server);
    rig.wifi->autoReconnectAll();
    CHECK(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
}

TEST_CASE("connect guard: a public address is refused before any request, and a user tap hears "
          "why",
          "[wifi][session][guard]") {
    ManagerRig rig;
    rig.server.ip = QStringLiteral("8.8.8.8");
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);

    CHECK(rig.errors() == 1);
    CHECK(connection(rig) == nullptr);
}

TEST_CASE("connect guard: a silent reconnect to a public address is refused without a word",
          "[wifi][session][guard]") {
    // A poisoned remembered entry is swept every 15 s: a line each time would be noise the user
    // cannot act on, and no background failure speaks.
    ManagerRig rig;
    rig.server.ip = QStringLiteral("8.8.8.8");
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    rig.wifi->connectTo(rig.server, ConnectIntent::RetryAfterDeath);

    CHECK(rig.errors() == 0);
    CHECK(connection(rig) == nullptr);
}

TEST_CASE("pairing guard: a PIN pair to a public address is refused, and the sheet hears it is "
          "unreachable",
          "[wifi][pairing][guard]") {
    ManagerRig rig;
    rig.server.ip = kPublicIp;

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));

    CHECK(rig.errors() == 1);
    CHECK(rig.pairingFailures == kOnlyUnreachable);
    CHECK_FALSE(rig.wifi->isPairingInFlight(rig.server.id()));
}

// ---- A pair meets the 409 before any session does, and re-offers the same way ----

namespace {

const QString kPairPath = QStringLiteral("/api/pair");

// A satellite one protocol behind: an offer above `ceiling`, on a pair or a session PUT, draws the
// 409 with its range; anything else is granted, with the session settled at the ceiling.
std::function<PairingAnswer(const SeenRequest&)> oneBehind(int ceiling) {
    return [ceiling](const SeenRequest& r) {
        const int offered = r.body.value(QStringLiteral("protocolVersion")).toInt();
        if (offered > ceiling) {
            return PairingAnswer{409, QJsonObject{{QStringLiteral("supported"), ceiling},
                                                  {QStringLiteral("supportedMin"),
                                                   dish::proto::kProtocolVersionMin}}};
        }
        PairingAnswer answer = dish::test::grantingEverything(r);
        if (r.path == kSessionPath) {
            answer.body.insert(QStringLiteral("protocolVersion"), ceiling);
        }
        return answer;
    };
}

std::vector<SeenRequest> requestsTo(const ManagerRig& rig, const QByteArray& method,
                                    const QString& path) {
    std::vector<SeenRequest> matching;
    for (const auto& r : rig.listener.requests()) {
        if (r.method == method && r.path == path) { matching.push_back(r); }
    }
    return matching;
}

int offeredVersionOf(const SeenRequest& r) {
    return r.body.value(QStringLiteral("protocolVersion")).toInt();
}

} // namespace

TEST_CASE("pairing: a connect with no key is offered again at the satellite's ceiling after the "
          "pair's 409, and the session that follows starts there",
          "[wifi][pairing][protocol]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const int ceiling = dish::proto::kProtocolVersion - 1;
    REQUIRE(ceiling >= dish::proto::kProtocolVersionMin);
    rig.listener.respond = oneBehind(ceiling);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    const auto pairs = requestsTo(rig, "POST", kPairPath);
    REQUIRE(pairs.size() == 2);
    CHECK(offeredVersionOf(pairs[0]) == dish::proto::kProtocolVersion);
    CHECK(offeredVersionOf(pairs[1]) == ceiling);
    const auto puts = requestsTo(rig, "PUT", kSessionPath);
    REQUIRE(puts.size() == 1);
    CHECK(offeredVersionOf(puts[0]) == ceiling);
    CHECK(connection(rig)->settledProtocolVersion() == ceiling);
    CHECK(connection(rig)->protocolCompat() == ProtocolCompat::SatelliteUpdateAvailable);
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
    CHECK(rig.errors() == 0);
}

TEST_CASE("pairing: a PIN pair is offered again at the satellite's ceiling after a 409, with the "
          "same PIN",
          "[wifi][pairing][protocol]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const int ceiling = dish::proto::kProtocolVersion - 1;
    REQUIRE(ceiling >= dish::proto::kProtocolVersionMin);
    rig.listener.respond = oneBehind(ceiling);

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

    const auto pairs = requestsTo(rig, "POST", kPairPath);
    REQUIRE(pairs.size() == 2);
    CHECK(offeredVersionOf(pairs[1]) == ceiling);
    CHECK(pairs[1].body.value(QStringLiteral("pin")).toString() == QStringLiteral("1234"));
    CHECK(offeredVersionOf(requestsTo(rig, "PUT", kSessionPath).at(0)) == ceiling);
    CHECK(rig.pairingFailures.empty());
    CHECK(rig.errors() == 0);
}

TEST_CASE("pairing: a pair's 409 that names no lower version ends the attempt instead of looping",
          "[wifi][pairing][protocol]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = [](const SeenRequest&) {
        return PairingAnswer{
            409, QJsonObject{{QStringLiteral("supported"), dish::proto::kProtocolVersion},
                             {QStringLiteral("supportedMin"), dish::proto::kProtocolVersionMin}}};
    };

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(rig.server.id()); }));

    CHECK(rig.listener.seen(kPairPath) == 1);
    CHECK(inState(rig, SessionState::Idle));
    CHECK(rig.pairingFailures == std::vector<QString>{QStringLiteral("versionMismatch")});
    CHECK(rig.errors() == 1);
}

namespace {

constexpr int kPreviousSlotLimit = 4;
constexpr int kStaleEpoch = 77;

PairingAnswer driverReport(const bool available, const QString& id = QStringLiteral("vigem")) {
    QJsonObject backend{{QStringLiteral("id"), id},
                        {QStringLiteral("supported"), true},
                        {QStringLiteral("available"), available}};
    if (!available) {
        backend.insert(QStringLiteral("errorCode"), QStringLiteral("DRIVER_MISSING"));
    }
    return {200, QJsonObject{{QStringLiteral("backend"), backend}}};
}

PairingAnswer failureAtPlug(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path == kCapabilitiesPath) {
        return driverReport(rig.listener.seen(kSlotControllerPath) == 0);
    }
    if (isSlotPut(request)) { return slotResult(QStringLiteral("backendUnavailable")); }
    return dish::test::grantingEverything(request);
}

PairingAnswer recoveryAtPlug(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path == kCapabilitiesPath) {
        return driverReport(rig.listener.seen(kSlotControllerPath) > 0);
    }
    if (isSlotPut(request)) { return slotResult(QStringLiteral("ok")); }
    return dish::test::grantingEverything(request);
}

PairingAnswer grantNumberedSession(const ManagerRig& rig, const SeenRequest& request) {
    auto response = dish::test::grantingEverything(request);
    if (request.method == "PUT" && request.path == kSessionPath) {
        const int session = rig.listener.seen(kSessionPath);
        response.body.insert(QStringLiteral("connectionId"), QStringLiteral("c-%1").arg(session));
    }
    return response;
}

PairingAnswer recoveryAtReconnect(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path != kCapabilitiesPath) { return grantNumberedSession(rig, request); }
    const bool recovered = rig.listener.seen(kCapabilitiesPath) > 1;
    auto response = driverReport(recovered);
    const auto version = recovered ? QStringLiteral("2.4.0") : QStringLiteral("2.0.0");
    response.body.insert(QStringLiteral("serverVersion"), version);
    return response;
}

PairingAnswer switchedDriver(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path != kCapabilitiesPath) { return failureAtPlug(rig, request); }
    const bool switched = rig.listener.seen(kCapabilitiesPath) > 1;
    const auto driver = switched ? QStringLiteral("hidmaestro") : QStringLiteral("vigem");
    const auto version = switched ? QStringLiteral("2.5.0") : QStringLiteral("2.1.0");
    auto response = driverReport(true, driver);
    response.body.insert(QStringLiteral("serverVersion"), version);
    return response;
}

PairingAnswer rejectedSlot(const SeenRequest& request) {
    if (!isSlotPut(request)) { return dish::test::grantingEverything(request); }
    return {401, QJsonObject{{QStringLiteral("error"), QStringLiteral("unauthorized")},
                             {QStringLiteral("code"), QStringLiteral("BAD_PROOF")}}};
}

PairingAnswer staleSlotFailure(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path == kCapabilitiesPath) { return driverReport(true); }
    if (isSlotPut(request)) {
        return slotResult(QStringLiteral("backendUnavailable"), kStaleEpoch);
    }
    return grantNumberedSession(rig, request);
}

PairingAnswer missingDriverOnPreviousHost(const SeenRequest& request) {
    if (request.path != kCapabilitiesPath) { return dish::test::grantingEverything(request); }
    auto response = driverReport(false);
    response.body.insert(QStringLiteral("maxControllers"), kPreviousSlotLimit);
    return response;
}

void holdSlotPut(ManagerRig& rig, WifiConnection& conn) {
    rig.listener.hold();
    conn.attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 1; }));
}

PairingAnswer renewingWithoutDriver(const SeenRequest& request) {
    auto response = dish::test::grantingEverything(request);
    if (request.path != kSessionPath) { return response; }
    const auto controllers = request.body.value(QStringLiteral("controllers")).toArray();
    if (controllers.isEmpty()) { return response; }
    const QJsonObject failed{{QStringLiteral("ctrlIdx"), 0},
                             {QStringLiteral("result"), QStringLiteral("backendUnavailable")}};
    response.body.insert(QStringLiteral("epoch"), 2);
    response.body.insert(QStringLiteral("controllers"), QJsonArray{failed});
    return response;
}

} // namespace

TEST_CASE("session renewal reports a failed controller even when capabilities omit the driver",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = renewingWithoutDriver;
    keyed(rig);
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    auto* const conn = connection(rig);
    conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 1; }));

    const auto client = conn->client();
    REQUIRE(client != nullptr);
    dish::net::SatelliteClientTestAccess::seedSendCounter(*client,
                                                          dish::reducer::kCounterRepushThreshold);
    dish::net::WifiConnectionTestAccess::tick(*conn);
    REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == 2; }));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(false));
}

TEST_CASE("controller sync: backendUnavailable triggers a fresh capabilities probe and marks "
          "backend unavailable",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return failureAtPlug(rig, request);
    };
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        const auto* conn = connection(rig);
        return conn != nullptr && conn->state() == SessionState::Live &&
               rig.listener.seen(kCapabilitiesPath) >= 1 &&
               conn->capabilitiesBackendAvailable() == std::optional<bool>(true);
    }));

    auto* const conn = connection(rig);
    REQUIRE(conn != nullptr);
    const int capsBefore = rig.listener.seen(kCapabilitiesPath);
    holdSlotPut(rig, *conn);
    rig.listener.releaseFirst("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return rig.listener.seen(kCapabilitiesPath) > capsBefore; }));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(false));
    REQUIRE(conn->lastCapabilities().has_value());
    CHECK(conn->lastCapabilities()->backendAvailable);

    rig.listener.release();
    REQUIRE(spinFor([&] {
        const auto& caps = conn->lastCapabilities();
        return caps.has_value() && !caps->backendAvailable;
    }));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(false));
}

TEST_CASE("capabilities probe: stale Session 1 reply is ignored after reconnect to Session 2",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return recoveryAtReconnect(rig, request);
    };
    keyed(rig);

    rig.listener.hold();

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    rig.listener.releaseFirst("PUT", kSessionPath);
    REQUIRE(spinFor([&] {
        return inState(rig, SessionState::Live) && rig.listener.seen(kCapabilitiesPath) == 1;
    }));

    rig.wifi->disconnectByUser(rig.server.id());
    CHECK(inState(rig, SessionState::Idle));

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
    rig.listener.releaseLast("PUT", kSessionPath);
    REQUIRE(spinFor([&] {
        return inState(rig, SessionState::Live) && rig.listener.seen(kCapabilitiesPath) == 2;
    }));
    rig.listener.releaseLast("GET", kCapabilitiesPath);
    REQUIRE(spinFor([&] {
        const auto* c = connection(rig);
        return c != nullptr && c->capabilitiesBackendAvailable() == std::optional<bool>(true) &&
               c->lastCapabilities().has_value() &&
               c->lastCapabilities()->serverVersion == QStringLiteral("2.4.0");
    }));

    rig.listener.release();
    settle(kNothingFollowsMs);
    const auto* conn = connection(rig);
    REQUIRE(conn != nullptr);
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(true));
    REQUIRE(conn->lastCapabilities().has_value());
    CHECK(conn->lastCapabilities()->serverVersion == QStringLiteral("2.4.0"));
}

TEST_CASE("capabilities probe: out-of-order earlier probe generation is ignored within one session",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return switchedDriver(rig, request);
    };
    keyed(rig);

    rig.listener.hold();
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    rig.listener.releaseFirst("PUT", kSessionPath);
    REQUIRE(spinFor([&] {
        return inState(rig, SessionState::Live) && rig.listener.seen(kCapabilitiesPath) == 1;
    }));

    auto* const conn = connection(rig);
    REQUIRE(conn != nullptr);
    conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 1; }));
    rig.listener.releaseFirst("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return rig.listener.seen(kCapabilitiesPath) == 2; }));

    rig.listener.releaseLast("GET", kCapabilitiesPath);
    REQUIRE(spinFor([&] {
        return conn->lastCapabilities().has_value() &&
               conn->lastCapabilities()->serverVersion == QStringLiteral("2.5.0");
    }));
    CHECK(conn->lastCapabilities()->backendId == QStringLiteral("hidmaestro"));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(false));

    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(conn->lastCapabilities()->serverVersion == QStringLiteral("2.5.0"));
    CHECK(conn->lastCapabilities()->backendId == QStringLiteral("hidmaestro"));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(false));
}

TEST_CASE("controller sync: late reply after disconnect or session swap is ignored",
          "[wifi][session][backend]") {
    SECTION("late 401 reply after disconnect does not drop key or park Stale") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = rejectedSlot;
        keyed(rig);

        rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));

        auto* const conn = connection(rig);
        REQUIRE(conn != nullptr);
        holdSlotPut(rig, *conn);

        rig.wifi->disconnectByUser(rig.server.id());
        REQUIRE(inState(rig, SessionState::Idle));

        const int capsBefore = rig.listener.seen(kCapabilitiesPath);
        rig.listener.release();
        settle(kNothingFollowsMs);

        CHECK(inState(rig, SessionState::Idle));
        CHECK(rig.store->sharedKey(rig.server.id()).has_value());
        CHECK(conn->lastAppliedEpoch() == -1);
        CHECK_FALSE(conn->capabilitiesBackendAvailable().has_value());
        CHECK(rig.listener.seen(kCapabilitiesPath) == capsBefore);
    }

    SECTION("late backendUnavailable reply from Session 1 does not taint Session 2") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = [&rig](const SeenRequest& request) {
            return staleSlotFailure(rig, request);
        };
        keyed(rig);

        rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
        auto* const conn = connection(rig);
        REQUIRE(conn != nullptr);
        REQUIRE(conn->connectionId() == QStringLiteral("c-1"));

        holdSlotPut(rig, *conn);
        rig.wifi->disconnectByUser(rig.server.id());
        rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
        rig.listener.releaseLast("PUT", kSessionPath);
        REQUIRE(spinFor([&] {
            return inState(rig, SessionState::Live) &&
                   conn->connectionId() == QStringLiteral("c-2") &&
                   rig.listener.seen(kCapabilitiesPath) >= 2;
        }));
        rig.listener.releaseLast("GET", kCapabilitiesPath);
        REQUIRE(spinFor(
            [&] { return conn->capabilitiesBackendAvailable() == std::optional<bool>(true); }));

        const int capsBefore = rig.listener.seen(kCapabilitiesPath);
        rig.listener.release();
        settle(kNothingFollowsMs);

        CHECK(conn->connectionId() == QStringLiteral("c-2"));
        CHECK(conn->lastAppliedEpoch() == 1);
        CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(true));
        CHECK(rig.listener.seen(kCapabilitiesPath) == capsBefore);
    }
}

TEST_CASE("controller sync: live slot recovery from unavailable capabilities heals immediately and "
          "re-probes capabilities",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return recoveryAtPlug(rig, request);
    };
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        const auto* c = connection(rig);
        return c != nullptr && c->state() == SessionState::Live &&
               c->capabilitiesBackendAvailable() == std::optional<bool>(false);
    }));

    auto* const conn = connection(rig);
    REQUIRE(conn != nullptr);
    const int capsBefore = rig.listener.seen(kCapabilitiesPath);
    holdSlotPut(rig, *conn);

    rig.listener.releaseFirst("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return rig.listener.seen(kCapabilitiesPath) > capsBefore; }));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(true));

    rig.listener.release();
    REQUIRE(spinFor([&] {
        return conn->lastCapabilities().has_value() && conn->lastCapabilities()->backendAvailable;
    }));
    CHECK(conn->capabilitiesBackendAvailable() == std::optional<bool>(true));
    CHECK_FALSE(conn->lastCapabilities()->backendErrorCode.has_value());
}

TEST_CASE("same-id address edit clears stale cached capabilities and backend availability",
          "[wifi][session][backend]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = missingDriverOnPreviousHost;
    keyed(rig);

    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        const auto* c = connection(rig);
        return c != nullptr && c->state() == SessionState::Live &&
               c->capabilitiesBackendAvailable() == std::optional<bool>(false);
    }));

    REQUIRE(connection(rig)->maxControllers() == kPreviousSlotLimit);

    rig.listener.hold();
    std::optional<WifiConnectionManager::EditAddressResult> result;
    rig.wifi->updateConnectionAddress(rig.server.id(), rig.server.ip, rig.server.httpPort,
                                      rig.server.udpPort + 1, QStringLiteral("Renamed PC"),
                                      [&result](const auto& out) { result = out; });
    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    CHECK(result->newId == rig.server.id());

    const auto* conn = connection(rig);
    REQUIRE(conn != nullptr);
    CHECK_FALSE(conn->lastCapabilities().has_value());
    CHECK(conn->maxControllers() == dish::models::CapabilitiesDto{}.maxControllers);
    CHECK_FALSE(conn->capabilitiesBackendAvailable().has_value());
    rig.listener.release();
    rig.wifi->disconnectByUser(rig.server.id());
}

namespace {

void requestRenewal(WifiConnection& conn) {
    const auto client = conn.client();
    REQUIRE(client != nullptr);
    dish::net::SatelliteClientTestAccess::seedSendCounter(*client,
                                                          dish::reducer::kCounterRepushThreshold);
    dish::net::WifiConnectionTestAccess::tick(conn);
}

PairingAnswer delayedSlotFailure(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path == kCapabilitiesPath) { return driverReport(true); }
    if (isSlotPut(request)) {
        const bool first = rig.listener.seen(kSlotControllerPath) == 1;
        if (first) { return slotResult(QStringLiteral("backendUnavailable"), kStaleEpoch); }
        return slotResult(QStringLiteral("ok"));
    }
    auto response = dish::test::grantingEverything(request);
    if (request.path != kSessionPath || rig.listener.seen(kSessionPath) == 1) { return response; }
    const auto live = slotResult(QStringLiteral("ok")).body.value(QStringLiteral("controller"));
    response.body.insert(QStringLiteral("epoch"), 2);
    response.body.insert(QStringLiteral("controllers"), QJsonArray{live});
    return response;
}

PairingAnswer delayedRemoval(const SeenRequest& request) {
    if (isSlotPut(request)) { return slotResult(QStringLiteral("ok")); }
    if (request.method == "DELETE" && request.path == kSlotControllerPath) {
        return {200, QJsonObject{{QStringLiteral("epoch"), kStaleEpoch}}};
    }
    return dish::test::grantingEverything(request);
}

PairingAnswer rejectedRenewal(const ManagerRig& rig, const SeenRequest& request) {
    if (request.path == kSessionPath && rig.listener.seen(kSessionPath) == 2) {
        return {401, QJsonObject{{QStringLiteral("code"), QStringLiteral("BAD_PROOF")}}};
    }
    return dish::test::grantingEverything(request);
}

WifiConnection* connectBackend(ManagerRig& rig) {
    REQUIRE(rig.listener.listening());
    keyed(rig);
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        return inState(rig, SessionState::Live) && rig.listener.seen(kCapabilitiesPath) == 1;
    }));
    return connection(rig);
}

} // namespace

TEST_CASE("a delayed slot failure cannot replace a newer live result at the same index",
          "[wifi][session][backend][delayed]") {
    ManagerRig rig;
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return delayedSlotFailure(rig, request);
    };
    auto* const conn = connectBackend(rig);
    REQUIRE(spinFor([&] { return conn->capabilitiesBackendAvailable() == true; }));
    holdSlotPut(rig, *conn);

    SECTION("renewal retained the connection id and client") {
        const auto client = conn->client();
        requestRenewal(*conn);
        REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
        rig.listener.releaseLast("PUT", kSessionPath);
        REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == 2; }));
        CHECK(conn->client() == client);
        CHECK(conn->connectionId() == QStringLiteral("c-1"));
    }
    SECTION("a new pad took the index") {
        conn->detachSlot(kSlot);
        conn->attachSlot(QStringLiteral("sdl:2"), dish::proto::kControllerTypeXbox, false, false,
                         false);
        REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 2; }));
        rig.listener.releaseLast("PUT", kSlotControllerPath);
        REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == 2; }));
    }
    SECTION("the same pad changed its descriptor") {
        conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, true, false);
        REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 2; }));
        rig.listener.releaseLast("PUT", kSlotControllerPath);
        REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == 2; }));
    }

    REQUIRE(conn->registeredBitmap() == 1U);
    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(conn->lastAppliedEpoch() == 2);
    CHECK(conn->registeredBitmap() == 1U);
    CHECK(conn->capabilitiesBackendAvailable() == true);
}

TEST_CASE("a delayed slot removal cannot change the replacement controller's epoch",
          "[wifi][session][backend][delayed]") {
    ManagerRig rig;
    rig.listener.respond = delayedRemoval;
    auto* const conn = connectBackend(rig);
    conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return conn->registeredBitmap() == 1U; }));
    rig.listener.hold();
    conn->detachSlot(kSlot);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 2; }));
    conn->attachSlot(QStringLiteral("sdl:2"), dish::proto::kControllerTypeXbox, false, false,
                     false);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 3; }));
    rig.listener.releaseLast("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return conn->registeredBitmap() == 1U; }));
    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(conn->lastAppliedEpoch() == 2);
}

TEST_CASE("a successful plug supersedes a pending negative capabilities probe",
          "[wifi][session][backend][delayed]") {
    ManagerRig rig;
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return recoveryAtPlug(rig, request);
    };
    REQUIRE(rig.listener.listening());
    keyed(rig);
    rig.listener.hold();
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 1; }));
    rig.listener.releaseFirst("PUT", kSessionPath);
    REQUIRE(spinFor([&] { return rig.listener.seen(kCapabilitiesPath) == 1; }));
    auto* const conn = connection(rig);
    REQUIRE(conn != nullptr);
    holdSlotPut(rig, *conn);
    rig.listener.releaseFirst("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return conn->registeredBitmap() == 1U; }));
    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(rig.listener.seen(kCapabilitiesPath) == 2);
    CHECK(conn->capabilitiesBackendAvailable() == true);
    REQUIRE(conn->lastCapabilities().has_value());
    CHECK(conn->lastCapabilities()->backendAvailable);
}

TEST_CASE("a delayed renewal refusal cannot revoke a freshly connected session",
          "[wifi][session][backend][delayed]") {
    ManagerRig rig;
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return rejectedRenewal(rig, request);
    };
    auto* const conn = connectBackend(rig);
    rig.listener.hold();
    requestRenewal(*conn);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
    rig.wifi->disconnectByUser(rig.server.id());
    rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 3; }));
    rig.listener.releaseLast("PUT", kSessionPath);
    REQUIRE(spinFor([&] { return inState(rig, SessionState::Live); }));
    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(inState(rig, SessionState::Live));
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
}

namespace {

const QString kOtherSlot = QStringLiteral("sdl:2");
constexpr int kFreshSlotEpoch = 4;

PairingAnswer holdingOldTopology(const ManagerRig& rig, const SeenRequest& request) {
    if (isSlotPut(request)) {
        const bool first = slotPuts(rig).size() == 1;
        return slotResult(QStringLiteral("ok"), first ? 2 : kFreshSlotEpoch);
    }
    if (request.path == kCapabilitiesPath) { return driverReport(true); }
    if (request.method == "DELETE" && request.path == kSlotControllerPath) {
        return {200, QJsonObject{{QStringLiteral("epoch"), 3}}};
    }
    return renewingWithoutDriver(request);
}

void replaceDuringRenewal(ManagerRig& rig, WifiConnection& conn) {
    conn.detachSlot(kSlot);
    conn.attachSlot(kOtherSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return slotPuts(rig).size() == 2; }));
}

PairingAnswer driftReply(const SeenRequest& request, const bool rejected) {
    if (request.method != "GET" || request.path != kGrantedSessionPath) {
        return dish::test::grantingEverything(request);
    }
    if (rejected) {
        return {401, QJsonObject{{QStringLiteral("code"), QStringLiteral("BAD_PROOF")}}};
    }
    auto response = dish::test::grantingEverything(request);
    response.body.insert(QStringLiteral("epoch"), kStaleEpoch);
    return response;
}

void startReconcile(ManagerRig& rig, WifiConnection& conn) {
    const auto client = conn.client();
    REQUIRE(client != nullptr);
    constexpr std::array<std::uint8_t, 4> token{0x10, 0x20, 0x30, 0x40};
    constexpr std::array<std::uint8_t, 32> key{0x5A};
    client->setConnectionParams(token, key, dish::proto::kProtocolVersion);
    const auto ack = dish::test::sealServerPacket(token, key, dish::proto::kMsgHeartbeatAck,
                                                  {0, 0, 0, kStaleEpoch, 0, 0}, 1);
    REQUIRE_FALSE(ack.empty());
    dish::net::SatelliteClientTestAccess::processIncoming(*client, ack.data(), ack.size());
    dish::net::WifiConnectionTestAccess::tick(conn);
    REQUIRE(spinFor([&] { return rig.listener.seen(kGrantedSessionPath) == 1; }));
}

void releaseRenewal(ManagerRig& rig) {
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
    rig.listener.releaseLast("PUT", kSessionPath);
    REQUIRE(spinFor([&] { return rig.listener.seen(kCapabilitiesPath) == 2; }));
}

PairingAnswer slotReply(const SeenRequest& request, const PairingAnswer& response) {
    if (isSlotPut(request)) { return response; }
    return dish::test::grantingEverything(request);
}

} // namespace

TEST_CASE("a held renewal only applies results to the owner and descriptor it sent",
          "[wifi][session][backend][overlap]") {
    ManagerRig rig;
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return holdingOldTopology(rig, request);
    };
    auto* const conn = connectBackend(rig);
    REQUIRE(spinFor([&] { return conn->capabilitiesBackendAvailable() == true; }));
    conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return conn->slotApplyResult(kSlot) == dish::proto::kApplyOk; }));
    rig.listener.hold();
    requestRenewal(*conn);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));

    SECTION("a new controller took the same index with an identical descriptor") {
        replaceDuringRenewal(rig, *conn);
    }
    SECTION("a new controller was already confirmed before the renewal landed") {
        replaceDuringRenewal(rig, *conn);
        rig.listener.releaseLast("PUT", kSlotControllerPath);
        REQUIRE(
            spinFor([&] { return conn->slotApplyResult(kOtherSlot) == dish::proto::kApplyOk; }));
    }
    SECTION("the same controller changed only its advertised capabilities") {
        conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, true, false);
        REQUIRE(spinFor([&] { return slotPuts(rig).size() == 2; }));
    }

    const QString owner = conn->slotIdForIndex(0);
    const auto before = conn->slotApplyResult(owner);
    releaseRenewal(rig);
    CHECK(conn->slotApplyResult(owner) == before);
    CHECK(conn->capabilitiesBackendAvailable() != false);
    CHECK(rig.errors() == 0);
    REQUIRE(spinFor([&] { return slotPuts(rig).size() == 3; }, kNothingFollowsMs));
    const auto current = conn->descriptorFor(owner);
    REQUIRE(current.has_value());
    const auto puts = slotPuts(rig);
    CHECK(puts.back().body == current->toJson());
    rig.listener.releaseLast("PUT", kSlotControllerPath);
    REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == kFreshSlotEpoch; }));
    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(conn->registeredBitmap() == 1U);
    CHECK(conn->slotApplyResult(owner) == dish::proto::kApplyOk);
    CHECK(conn->lastAppliedEpoch() == kFreshSlotEpoch);
}

TEST_CASE("a held renewal deletes a removed slot without reporting its old failure",
          "[wifi][session][backend][overlap]") {
    ManagerRig rig;
    rig.listener.respond = [&rig](const SeenRequest& request) {
        return holdingOldTopology(rig, request);
    };
    auto* const conn = connectBackend(rig);
    REQUIRE(spinFor([&] { return conn->capabilitiesBackendAvailable() == true; }));
    conn->attachSlot(kSlot, dish::proto::kControllerTypeXbox, false, false, false);
    REQUIRE(spinFor([&] { return conn->slotApplyResult(kSlot) == dish::proto::kApplyOk; }));
    rig.listener.hold();
    requestRenewal(*conn);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSessionPath) == 2; }));
    conn->detachSlot(kSlot);
    REQUIRE(spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 2; }));
    releaseRenewal(rig);
    CHECK(conn->capabilitiesBackendAvailable() != false);
    REQUIRE(
        spinFor([&] { return rig.listener.seen(kSlotControllerPath) == 3; }, kNothingFollowsMs));
    rig.listener.release();
    REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == 3; }));
    CHECK(conn->registeredBitmap() == 0U);
}

TEST_CASE("a stale reconcile cannot revise or revoke a renewed or replacement session",
          "[wifi][session][backend][overlap]") {
    ManagerRig rig;
    bool rejected = true;
    rig.listener.respond = [&rejected](const SeenRequest& request) {
        return driftReply(request, rejected);
    };
    auto* const conn = connectBackend(rig);
    const auto client = conn->client();
    rig.listener.hold();

    SECTION("a refusal arrived after a reconnect") {
        startReconcile(rig, *conn);
        rig.wifi->disconnectByUser(rig.server.id());
        rig.wifi->connectTo(rig.server, ConnectIntent::UserInitiated);
        releaseRenewal(rig);
        REQUIRE(conn->client() != client);
    }
    SECTION("a refusal arrived after renewal on the same socket") {
        startReconcile(rig, *conn);
        requestRenewal(*conn);
        releaseRenewal(rig);
        REQUIRE(conn->client() == client);
    }
    SECTION("a successful view arrived after renewal on the same socket") {
        rejected = false;
        startReconcile(rig, *conn);
        requestRenewal(*conn);
        releaseRenewal(rig);
        REQUIRE(conn->client() == client);
    }

    rig.listener.release();
    settle(kNothingFollowsMs);
    CHECK(inState(rig, SessionState::Live));
    CHECK(conn->lastAppliedEpoch() == 1);
    CHECK(rig.store->sharedKey(rig.server.id()).has_value());
}

TEST_CASE("a current reconcile still accepts matching state and handles terminal auth",
          "[wifi][session][backend][overlap]") {
    ManagerRig rig;
    bool rejected = false;
    rig.listener.respond = [&rejected](const SeenRequest& request) {
        return driftReply(request, rejected);
    };
    auto* const conn = connectBackend(rig);
    SECTION("a matching view adopts its epoch") {
        startReconcile(rig, *conn);
        REQUIRE(spinFor([&] { return conn->lastAppliedEpoch() == kStaleEpoch; }));
        CHECK(inState(rig, SessionState::Live));
    }
    SECTION("a refusal revokes the live credential") {
        rejected = true;
        startReconcile(rig, *conn);
        REQUIRE(spinFor([&] { return !rig.store->sharedKey(rig.server.id()).has_value(); }));
        CHECK_FALSE(inState(rig, SessionState::Live));
    }
}

TEST_CASE("an unreadable controller reply ends the pending apply on its own slot",
          "[wifi][session][backend][overlap]") {
    ManagerRig rig;
    PairingAnswer answer{200, QJsonObject{{QStringLiteral("epoch"), kStaleEpoch}}};
    SECTION("no controller in the response") {}
    SECTION("controller is malformed") {
        answer.body.insert(QStringLiteral("controller"), QStringLiteral("invalid"));
    }
    SECTION("controller has no apply result") {
        answer.body.insert(QStringLiteral("controller"),
                           QJsonObject{{QStringLiteral("ctrlIdx"), 0}});
    }
    SECTION("controller is for another index") {
        answer.body.insert(QStringLiteral("controller"),
                           QJsonObject{{QStringLiteral("ctrlIdx"), 1},
                                       {QStringLiteral("result"), QStringLiteral("ok")}});
    }
    SECTION("controller omits its index on slot zero") {
        answer.body.insert(QStringLiteral("controller"),
                           QJsonObject{{QStringLiteral("result"), QStringLiteral("ok")}});
    }
    SECTION("a malformed index cannot stand in for slot zero") {
        answer.body.insert(QStringLiteral("controller"),
                           QJsonObject{{QStringLiteral("ctrlIdx"), QStringLiteral("broken")},
                                       {QStringLiteral("result"), QStringLiteral("ok")}});
    }
    SECTION("server rejected a request despite an apparent success in the body") {
        answer = slotResult(QStringLiteral("ok"), kStaleEpoch);
        answer.status = 503;
    }

    rig.listener.respond = [&answer](const SeenRequest& request) {
        return slotReply(request, answer);
    };
    auto* const conn = connectBackend(rig);
    holdSlotPut(rig, *conn);
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
    rig.listener.release();
    REQUIRE(spinFor([&] { return conn->slotApplyResult(kSlot).has_value(); }));
    CHECK(conn->slotApplyResult(kSlot) == dish::proto::kApplyUnknown);
    CHECK(conn->registeredBitmap() == 0U);
    CHECK(conn->lastAppliedEpoch() == 1);
    CHECK(inState(rig, SessionState::Live));
    CHECK(rig.errors() == 1);
}
