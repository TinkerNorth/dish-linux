// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// End-to-end manual Satellite flows over the real WifiConnectionManager,
// ConnectionStore, ConnectionHub, ConnectionCoordinator, and loopback TLS
// FakePairingListener: custom UDP streaming port + custom Name plumbing,
// pairing-cancel ghost-row cleanup, and hostname reconnect re-resolution with
// TOFU certificate-pin migration.

#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/ConnectionCoordinator.h"
#include "core/net/Tofu.h"

#include "FakePairingListener.h"
#include "ManagerRig.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

using dish::composer::ConnectionCoordinator;
using dish::models::DiscoveredServer;
using dish::net::ConnectIntent;
using dish::net::ConnectionEventKind;
using dish::net::ConnectionHub;
using dish::net::ReversePairingPhase;
using dish::net::SessionState;
using dish::net::WifiConnectionManager;
using dish::test::ManagerRig;
using dish::test::PairingAnswer;
using dish::test::SeenRequest;
using dish::test::spinFor;

namespace {

const QString kPairPath = QStringLiteral("/api/pair");
const QString kStatusPath = QStringLiteral("/api/pair/status");

QString certFingerprintOf(const QByteArray& der) {
    return QString::fromStdString(
        dish::net::sha256FingerprintHex(reinterpret_cast<const std::uint8_t*>(der.constData()),
                                        static_cast<std::size_t>(der.size())));
}

// A satellite that rejects PIN-less connect probes with AuthRequired, stages Path-B
// reverse pairing as pending, and accepts Path-A forward PIN "1234".
PairingAnswer pairingRequiredUnlessPin1234(const SeenRequest& r) {
    if (r.path == kPairPath) {
        if (r.body.value(QStringLiteral("pin")).toString() == QStringLiteral("1234")) {
            return PairingAnswer{
                200, QJsonObject{{QStringLiteral("ok"), true},
                                 {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
        }
        if (!r.body.value(QStringLiteral("clientPin")).toString().isEmpty()) {
            return PairingAnswer{
                200, QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("pending"), true}}};
        }
        return PairingAnswer{200, QJsonObject{{QStringLiteral("ok"), false}}};
    }
    if (r.path == kStatusPath) {
        return PairingAnswer{200,
                             QJsonObject{{QStringLiteral("status"), QStringLiteral("pending")}}};
    }
    return dish::test::grantingEverything(r);
}

} // namespace

TEST_CASE(
    "custom satellite: custom udpPort, custom name, and dual-stack hostname persist end to end",
    "[wifi][custom][udp]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    rig.wifi->setHostLookupForTest(
        [](const QString& host, WifiConnectionManager::HostLookupCallback done) {
            REQUIRE(host == QStringLiteral("gaming-pc.ts.net"));
            // Tailscale MagicDNS returns ULA IPv6 alongside private/CGNAT IPv4; loopback
            // exercises the live TLS + UDP socket path without external network traffic.
            done(QStringList{QStringLiteral("fd7a:115c:a1e0::1"), QStringLiteral("127.0.0.1")}, {});
        });

    const int customUdp = rig.server.udpPort;
    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("gaming-pc.ts.net"), rig.listener.port(), customUdp,
        [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
        QStringLiteral("Tailscale Rig"));

    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    CHECK_FALSE(result->pairingStarted);

    const QString expectedId = QStringLiteral("wifi:gaming-pc.ts.net:%1").arg(customUdp);
    auto* conn = rig.wifi->get(expectedId);
    REQUIRE(conn != nullptr);
    CHECK(conn->state() == SessionState::Live);
    CHECK(conn->server().ip == QStringLiteral("127.0.0.1"));
    CHECK(conn->server().hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(conn->server().name == QStringLiteral("Tailscale Rig"));
    CHECK(conn->server().udpPort == customUdp);
    CHECK(conn->server().httpPort == rig.listener.port());

    const auto remembered = rig.store->remembered();
    REQUIRE(remembered.size() == 1);
    CHECK(remembered[0].id == expectedId);
    CHECK(remembered[0].ip == QStringLiteral("127.0.0.1"));
    CHECK(remembered[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(remembered[0].name == QStringLiteral("Tailscale Rig"));
    CHECK(remembered[0].udpPort == customUdp);

    rig.wifi->disconnect(expectedId);
}

TEST_CASE("custom satellite: cancelling pairing drops the transient ghost row and unguarded pin",
          "[wifi][custom][ghost]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = pairingRequiredUnlessPin1234;

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    ConnectionCoordinator coord(rig.wifi.get(), &hub);

    const int customUdp = rig.server.udpPort;
    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), rig.listener.port(), customUdp,
        [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
        QStringLiteral("Temp Box"));

    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    REQUIRE(result->pairingStarted);
    REQUIRE(rig.events.size() == 1);
    REQUIRE(rig.events.front().kind == ConnectionEventKind::PairingRequired);

    const DiscoveredServer pairingTarget = rig.events.front().server;
    const QString targetId = pairingTarget.id();
    REQUIRE(targetId == QStringLiteral("wifi:127.0.0.1:%1").arg(customUdp));
    REQUIRE(rig.wifi->get(targetId) != nullptr);

    // PairingDialog opens and starts reverse pairing; clicking "New code" must keep the target
    // tracked as transient until either pairing succeeds or the dialog is cancelled.
    rig.wifi->requestReversePairing(pairingTarget);
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(targetId); }));
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);

    rig.wifi->requestReversePairing(pairingTarget);
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(targetId); }));
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    REQUIRE(rig.wifi->get(targetId) != nullptr);

    // User cancels PairingDialog: no ghost row may remain in connections_, coordinator, or pins.
    rig.wifi->cancelReversePairing();
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::Idle);
    CHECK(rig.wifi->get(targetId) == nullptr);
    CHECK(rig.wifi->connections().isEmpty());
    CHECK(rig.store->remembered().isEmpty());
    CHECK(coord.connections().value().empty());
    CHECK_FALSE(
        rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());
}

TEST_CASE("custom satellite: completing forward PIN pair survives PairingDialog close cancel",
          "[wifi][custom][ghost]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = pairingRequiredUnlessPin1234;

    const int customUdp = rig.server.udpPort;
    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), rig.listener.port(), customUdp,
        [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
        QStringLiteral("Paired Box"));

    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    REQUIRE(result->pairingStarted);
    const DiscoveredServer pairingTarget = rig.events.front().server;
    const QString targetId = pairingTarget.id();

    rig.wifi->requestReversePairing(pairingTarget);
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(targetId); }));

    // Forward PIN wins the race, then PairingDialog::onClosed calls cancelReversePairing().
    rig.wifi->pairWithPin(pairingTarget, QStringLiteral("1234"));
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(targetId);
        return c != nullptr && c->state() == SessionState::Live;
    }));
    rig.wifi->cancelReversePairing();

    auto* conn = rig.wifi->get(targetId);
    REQUIRE(conn != nullptr);
    CHECK(conn->state() == SessionState::Live);
    CHECK(rig.store->sharedKey(targetId) == dish::test::kFixtureSharedKey);
    REQUIRE(rig.store->remembered().size() == 1);
    CHECK(rig.store->remembered()[0].name == QStringLiteral("Paired Box"));
    CHECK(rig.store->remembered()[0].udpPort == customUdp);

    rig.wifi->disconnect(targetId);
}

TEST_CASE("custom satellite: hostname reconnect re-resolves IP and migrates TLS pin before dialing",
          "[wifi][custom][hostname]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    // Seed a remembered host whose old Tailscale IP is stale, with the real listener's cert
    // pinned under the old IP.
    const int customUdp = rig.server.udpPort;
    DiscoveredServer saved;
    saved.name = QStringLiteral("Tailscale Desktop");
    saved.ip = QStringLiteral("100.64.0.55");
    saved.hostname = QStringLiteral("gaming-pc.ts.net");
    saved.httpPort = rig.listener.port();
    saved.pairPort = rig.listener.port();
    saved.udpPort = customUdp;
    const QString savedId = saved.id();
    REQUIRE(savedId == QStringLiteral("wifi:gaming-pc.ts.net:%1").arg(customUdp));

    const QString realFp = certFingerprintOf(rig.listener.certDer());
    rig.store->remember(saved);
    rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);
    rig.store->facade().pins().pin(QStringLiteral("100.64.0.55"), realFp);

    int lookups = 0;
    rig.wifi->setHostLookupForTest(
        [&](const QString& host, WifiConnectionManager::HostLookupCallback done) {
            ++lookups;
            CHECK(host == QStringLiteral("gaming-pc.ts.net"));
            done(QStringList{QStringLiteral("fd7a:115c:a1e0::1"), QStringLiteral("127.0.0.1")}, {});
        });

    rig.wifi->autoReconnectAll();
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(savedId);
        return c != nullptr && c->state() == SessionState::Live;
    }));

    CHECK(lookups == 1);
    auto* conn = rig.wifi->get(savedId);
    REQUIRE(conn != nullptr);
    CHECK(conn->server().ip == QStringLiteral("127.0.0.1"));
    CHECK(conn->server().hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(conn->server().udpPort == customUdp);

    // Persisted row and TLS cert pin both moved cleanly to the newly resolved IP.
    const auto rows = rig.store->remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == savedId);
    CHECK(rows[0].ip == QStringLiteral("127.0.0.1"));
    CHECK(rows[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
    CHECK_FALSE(
        rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.55")).has_value());

    rig.wifi->disconnect(savedId);
}

TEST_CASE("custom satellite: hostname reconnect refuses public IP and enforces migrated TOFU pin",
          "[wifi][custom][hostname][security]") {
    SECTION("public IP answer refuses connection without dialing stale IP") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;

        DiscoveredServer saved;
        saved.name = QStringLiteral("Remote");
        saved.ip = QStringLiteral("127.0.0.1");
        saved.hostname = QStringLiteral("hijacked.ts.net");
        saved.httpPort = rig.listener.port();
        saved.pairPort = rig.listener.port();
        saved.udpPort = rig.server.udpPort;
        const QString savedId = saved.id();
        rig.store->remember(saved);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("8.8.8.8")}, {});
            });

        rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
        CHECK(rig.errors() == 1);
        CHECK(rig.listener.requests().empty());
        auto* conn = rig.wifi->get(savedId);
        REQUIRE(conn != nullptr);
        CHECK(conn->state() == SessionState::Idle);
    }

    SECTION("migrated TOFU pin blocks a different certificate at the new IP") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;

        DiscoveredServer saved;
        saved.name = QStringLiteral("Tailscale Box");
        saved.ip = QStringLiteral("100.64.0.88");
        saved.hostname = QStringLiteral("box.ts.net");
        saved.httpPort = rig.listener.port();
        saved.pairPort = rig.listener.port();
        saved.udpPort = rig.server.udpPort;
        const QString savedId = saved.id();
        rig.store->remember(saved);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);
        // Pin an unrelated fingerprint at the old IP; after DNS moves the host to 127.0.0.1,
        // the migrated pin must reject the listener's real cert before sending any proof.
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.88"),
                                       QString(64, QLatin1Char('0')));

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return rig.errors() == 1; }));
        CHECK(rig.listener.requests().empty());
        auto* conn = rig.wifi->get(savedId);
        REQUIRE(conn != nullptr);
        CHECK(conn->state() == SessionState::Idle);
        // Unverified address change must NOT overwrite stored IP or old cert pin.
        REQUIRE(rig.store->remembered().size() == 1);
        CHECK(rig.store->remembered()[0].ip == QStringLiteral("100.64.0.88"));
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.88")) ==
              QString(64, QLatin1Char('0')));
        CHECK_FALSE(
            rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());
    }
}

TEST_CASE("P0 security: IP collision with paired Host B refuses before dialing and preserves pins",
          "[wifi][custom][hostname][security]") {
    SECTION("Host A resolving onto paired remembered-only Host B refuses without dialing") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString fpB = certFingerprintOf(rig.listener.certDer());
        const QString fpA = QString(64, QLatin1Char('a'));
        REQUIRE(fpA != fpB);

        // Host A is paired at 100.64.0.1 with fpA.
        DiscoveredServer hostA;
        hostA.name = QStringLiteral("Host A");
        hostA.ip = QStringLiteral("100.64.0.1");
        hostA.hostname = QStringLiteral("host-a.ts.net");
        hostA.httpPort = rig.listener.port();
        hostA.pairPort = rig.listener.port();
        hostA.udpPort = rig.server.udpPort;
        const QString idA = hostA.id();
        rig.store->remember(hostA);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, idA);
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.1"), fpA);

        // Host B is paired at 127.0.0.1 with fpB, stored ONLY in remembered() (never opened in
        // connections_ — also exercises pinGuardsAPairingAt checking remembered()).
        DiscoveredServer hostB;
        hostB.machineId = QStringLiteral("host-b");
        hostB.name = QStringLiteral("Host B");
        hostB.ip = QStringLiteral("127.0.0.1");
        hostB.httpPort = rig.listener.port();
        hostB.pairPort = rig.listener.port();
        hostB.udpPort = rig.server.udpPort;
        rig.store->remember(hostB);
        rig.store->setSharedKey(QString(64, QLatin1Char('b')), hostB.id());
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"), fpB);
        REQUIRE(rig.wifi->get(hostB.id()) == nullptr);

        // DNS for Host A now points to Host B's IP (127.0.0.1).
        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(hostA, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return rig.errors() == 1; }));
        // Must refuse BEFORE opening a socket or sending Host A's credentials to Host B.
        CHECK(rig.listener.requests().empty());
        CHECK(rig.listener.bytesReceived() == 0);
        // Both pins and Host A's last-known-good IP remain completely intact.
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.1")) == fpA);
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == fpB);
        for (const auto& r : rig.store->remembered()) {
            if (r.id == idA) { CHECK(r.ip == QStringLiteral("100.64.0.1")); }
        }
    }

    SECTION("remembered-only paired host guards its IP pin even before any connection is created") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString fpStored = QString(64, QLatin1Char('c'));
        REQUIRE(fpStored != certFingerprintOf(rig.listener.certDer()));

        DiscoveredServer hostB;
        hostB.machineId = QStringLiteral("remembered-only-guard");
        hostB.name = QStringLiteral("Guarded Box");
        hostB.ip = QStringLiteral("127.0.0.1");
        hostB.httpPort = rig.listener.port();
        hostB.pairPort = rig.listener.port();
        hostB.udpPort = rig.server.udpPort;
        rig.store->remember(hostB);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, hostB.id());
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"), fpStored);
        REQUIRE(rig.wifi->get(hostB.id()) == nullptr);

        QUdpSocket otherUdp;
        REQUIRE(otherUdp.bind(QHostAddress::LocalHost, 0));
        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("127.0.0.1"), rig.listener.port(), otherUdp.localPort(),
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; });

        REQUIRE(spinFor([&] { return result.has_value(); }));
        CHECK_FALSE(result->ok);
        CHECK(rig.listener.requests().empty());
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) ==
              fpStored);
    }
}

TEST_CASE("P0 integrity: unverified move leaves store intact; stale unguarded pin yields to real "
          "host; shared-IP siblings keep their pin",
          "[wifi][custom][hostname][security]") {
    SECTION("unreachable new IP does not overwrite last-known-good IP or old pin") {
        ManagerRig rig;
        const int deadPort = dish::test::closedLoopbackPort();
        REQUIRE(deadPort > 0);
        const QString fpA = QString(64, QLatin1Char('d'));

        DiscoveredServer saved;
        saved.name = QStringLiteral("Offline Box");
        saved.ip = QStringLiteral("100.64.0.70");
        saved.hostname = QStringLiteral("offline-box.ts.net");
        saved.httpPort = deadPort;
        saved.pairPort = deadPort;
        saved.udpPort = rig.server.udpPort;
        const QString savedId = saved.id();
        rig.store->remember(saved);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.70"), fpA);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] { return rig.errors() == 1; }));
        REQUIRE(rig.store->remembered().size() == 1);
        CHECK(rig.store->remembered()[0].ip == QStringLiteral("100.64.0.70"));
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.70")) == fpA);
        CHECK_FALSE(
            rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());
    }

    SECTION("stale unguarded pin at new IP does not block legitimate host presenting oldPin") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString realFp = certFingerprintOf(rig.listener.certDer());
        const QString staleFp = QString(64, QLatin1Char('e'));
        REQUIRE(staleFp != realFp);

        DiscoveredServer saved;
        saved.name = QStringLiteral("Moving Box");
        saved.ip = QStringLiteral("100.64.0.71");
        saved.hostname = QStringLiteral("moving-box.ts.net");
        saved.httpPort = rig.listener.port();
        saved.pairPort = rig.listener.port();
        saved.udpPort = rig.server.udpPort;
        const QString savedId = saved.id();
        rig.store->remember(saved);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.71"), realFp);
        // Stale unguarded pin (no paired satellite references 127.0.0.1).
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"), staleFp);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] {
            auto* c = rig.wifi->get(savedId);
            return c != nullptr && c->state() == SessionState::Live;
        }));
        CHECK(rig.store->remembered()[0].ip == QStringLiteral("127.0.0.1"));
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
        CHECK_FALSE(rig.store->facade()
                        .pins()
                        .pinnedFingerprint(QStringLiteral("100.64.0.71"))
                        .has_value());
        rig.wifi->disconnect(savedId);
    }

    SECTION("shared-IP sibling pin survives both address migration and forget") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString realFp = certFingerprintOf(rig.listener.certDer());

        DiscoveredServer boxA;
        boxA.name = QStringLiteral("Box A");
        boxA.ip = QStringLiteral("100.64.0.55");
        boxA.hostname = QStringLiteral("box-a.ts.net");
        boxA.httpPort = rig.listener.port();
        boxA.pairPort = rig.listener.port();
        boxA.udpPort = rig.server.udpPort;

        QUdpSocket udpB;
        REQUIRE(udpB.bind(QHostAddress::LocalHost, 0));
        DiscoveredServer boxB;
        boxB.name = QStringLiteral("Box B");
        boxB.ip = QStringLiteral("100.64.0.55");
        boxB.hostname = QStringLiteral("box-b.ts.net");
        boxB.httpPort = rig.listener.port();
        boxB.pairPort = rig.listener.port();
        boxB.udpPort = udpB.localPort();

        rig.store->remember(boxA);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, boxA.id());
        rig.store->remember(boxB);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, boxB.id());
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.55"), realFp);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(boxA, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] {
            auto* c = rig.wifi->get(boxA.id());
            return c != nullptr && c->state() == SessionState::Live;
        }));
        // Box A migrated to 127.0.0.1, while Box B's pin at 100.64.0.55 survived!
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.55")) ==
              realFp);

        // Add Box C sharing 127.0.0.1; forgetting Box A must preserve 127.0.0.1's pin for Box C.
        QUdpSocket udpC;
        REQUIRE(udpC.bind(QHostAddress::LocalHost, 0));
        DiscoveredServer boxC;
        boxC.name = QStringLiteral("Box C");
        boxC.ip = QStringLiteral("127.0.0.1");
        boxC.hostname = QStringLiteral("box-c.ts.net");
        boxC.httpPort = rig.listener.port();
        boxC.pairPort = rig.listener.port();
        boxC.udpPort = udpC.localPort();
        rig.store->remember(boxC);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, boxC.id());

        rig.wifi->forget(boxA.id());
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.55")) ==
              realFp);
    }
}

TEST_CASE("P1 customTargetFor: upgrades legacy IP-only row cleanly and isolates distinct hostnames",
          "[wifi][custom][hostname]") {
    SECTION("re-adding paired IP-only host via hostname upgrades row & key without re-pair") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        // Reject un-PINned /api/pair so any key-orphaning immediately fails the test!
        rig.listener.respond = pairingRequiredUnlessPin1234;

        const int customUdp = rig.server.udpPort;
        DiscoveredServer legacy;
        legacy.name = QStringLiteral("127.0.0.1");
        legacy.ip = QStringLiteral("127.0.0.1");
        legacy.httpPort = rig.listener.port();
        legacy.pairPort = rig.listener.port();
        legacy.udpPort = customUdp;
        const QString legacyId = legacy.id();
        REQUIRE(legacyId == QStringLiteral("wifi:127.0.0.1:%1").arg(customUdp));
        rig.store->remember(legacy);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, legacyId);
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"),
                                       certFingerprintOf(rig.listener.certDer()));

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("gaming-pc.ts.net"), rig.listener.port(), customUdp,
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
            QStringLiteral("Gaming PC"));

        REQUIRE(spinFor([&] { return result.has_value(); }));
        REQUIRE(result->ok);
        CHECK_FALSE(result->pairingStarted);

        const QString hostId = QStringLiteral("wifi:gaming-pc.ts.net:%1").arg(customUdp);
        CHECK(rig.wifi->get(legacyId) == nullptr);
        auto* conn = rig.wifi->get(hostId);
        REQUIRE(conn != nullptr);
        CHECK(conn->state() == SessionState::Live);
        CHECK(rig.wifi->connections().size() == 1);
        REQUIRE(rig.store->remembered().size() == 1);
        CHECK(rig.store->remembered()[0].id == hostId);
        CHECK(rig.store->sharedKey(hostId) == dish::test::kFixtureSharedKey);
        CHECK_FALSE(rig.store->sharedKey(legacyId).has_value());
        rig.wifi->disconnect(hostId);
    }

    SECTION("different non-empty hostname resolving to same IP does not hijack existing row") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;

        const int customUdp = rig.server.udpPort;
        DiscoveredServer hostA;
        hostA.name = QStringLiteral("PC A");
        hostA.ip = QStringLiteral("127.0.0.1");
        hostA.hostname = QStringLiteral("pc-a.ts.net");
        hostA.httpPort = rig.listener.port();
        hostA.pairPort = rig.listener.port();
        hostA.udpPort = customUdp;
        const QString idA = hostA.id();
        rig.store->remember(hostA);
        rig.store->setSharedKey(QString(64, QLatin1Char('a')), idA);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("pc-b.ts.net"), rig.listener.port(), customUdp,
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
            QStringLiteral("PC B"));

        REQUIRE(spinFor([&] { return result.has_value(); }));
        REQUIRE(result->ok);
        const QString idB = QStringLiteral("wifi:pc-b.ts.net:%1").arg(customUdp);
        CHECK(rig.store->sharedKey(idA) == QString(64, QLatin1Char('a')));
        CHECK(rig.store->sharedKey(idB).has_value());
        CHECK(rig.store->remembered().size() == 2);
        rig.wifi->disconnect(idB);
    }
}

TEST_CASE("P1 Live fast-path reconnects cleanly when custom httpPort changes",
          "[wifi][custom][udp]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    dish::test::FakePairingListener secondListener;
    REQUIRE(secondListener.listening());
    secondListener.respond = dish::test::grantingEverything;
    REQUIRE(secondListener.port() != rig.listener.port());

    const int customUdp = rig.server.udpPort;
    std::optional<WifiConnectionManager::CustomConnectResult> first;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), rig.listener.port(), customUdp,
        [&](const WifiConnectionManager::CustomConnectResult& r) { first = r; });
    REQUIRE(spinFor([&] { return first.has_value(); }));
    REQUIRE(first->ok);

    const QString id = QStringLiteral("wifi:127.0.0.1:%1").arg(customUdp);
    REQUIRE(rig.wifi->get(id) != nullptr);
    REQUIRE(rig.wifi->get(id)->state() == SessionState::Live);
    REQUIRE(rig.wifi->get(id)->server().httpPort == rig.listener.port());

    // Re-add the same IP and UDP port but on secondListener's HTTPS port: must NOT short-circuit
    // on the Live fast-path, must reconnect to secondListener!
    std::optional<WifiConnectionManager::CustomConnectResult> second;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), secondListener.port(), customUdp,
        [&](const WifiConnectionManager::CustomConnectResult& r) { second = r; });
    REQUIRE(spinFor([&] { return second.has_value(); }));
    REQUIRE(second->ok);
    CHECK(secondListener.seen(QStringLiteral("/api/connections")) >= 1);
    REQUIRE(rig.wifi->get(id) != nullptr);
    CHECK(rig.wifi->get(id)->state() == SessionState::Live);
    CHECK(rig.wifi->get(id)->server().httpPort == secondListener.port());
    rig.wifi->disconnect(id);
}

TEST_CASE("P2 discovery lifecycle: retires collapsed legacy connections and does not thrash live "
          "session IP/pin",
          "[wifi][custom][discovery]") {
    SECTION("upgrading an idle legacy connection to mid:<id> retires the legacy connections_ row") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        const int customUdp = rig.server.udpPort;
        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("desk.ts.net"), rig.listener.port(), customUdp,
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; });
        REQUIRE(spinFor([&] { return result.has_value(); }));
        REQUIRE(result->ok);

        const QString legacyId = QStringLiteral("wifi:desk.ts.net:%1").arg(customUdp);
        rig.wifi->disconnectByUser(legacyId);
        REQUIRE(rig.wifi->get(legacyId) != nullptr);
        REQUIRE(rig.wifi->get(legacyId)->state() == SessionState::Idle);

        // LAN discovery now announces the same box with a stable machineId.
        DiscoveredServer lan;
        lan.machineId = QStringLiteral("m-desk");
        lan.name = QStringLiteral("Desk");
        lan.ip = QStringLiteral("127.0.0.1");
        lan.httpPort = rig.listener.port();
        lan.pairPort = rig.listener.port();
        lan.udpPort = customUdp;
        rig.wifi->applyDiscoveryForTest({lan});

        // Legacy connections_ entry must be retired so no duplicate sits beside mid:m-desk.
        CHECK(rig.wifi->get(legacyId) == nullptr);
        REQUIRE(rig.store->remembered().size() == 1);
        CHECK(rig.store->remembered()[0].id == QStringLiteral("mid:m-desk"));
        CHECK(rig.store->remembered()[0].hostname == QStringLiteral("desk.ts.net"));
        rig.wifi->disconnect(QStringLiteral("mid:m-desk"));
    }

    SECTION("LAN discovery while Live on Tailscale/loopback does not overwrite live IP or pin") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString realFp = certFingerprintOf(rig.listener.certDer());

        DiscoveredServer liveBox;
        liveBox.machineId = QStringLiteral("m-live");
        liveBox.name = QStringLiteral("Live Rig");
        liveBox.ip = QStringLiteral("127.0.0.1");
        liveBox.hostname = QStringLiteral("live-rig.ts.net");
        liveBox.httpPort = rig.listener.port();
        liveBox.pairPort = rig.listener.port();
        liveBox.udpPort = rig.server.udpPort;
        rig.store->remember(liveBox);
        rig.store->setSharedKey(dish::test::kFixtureSharedKey, liveBox.id());
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"), realFp);

        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        rig.wifi->connectTo(liveBox, ConnectIntent::UserInitiated);
        REQUIRE(spinFor([&] {
            auto* c = rig.wifi->get(liveBox.id());
            return c != nullptr && c->state() == SessionState::Live;
        }));

        // A LAN broadcast for the same machineId arrives on a different IP while Live.
        DiscoveredServer lanBeacon = liveBox;
        lanBeacon.ip = QStringLiteral("192.168.1.50");
        lanBeacon.hostname.clear();
        rig.wifi->applyDiscoveryForTest({lanBeacon});

        auto* conn = rig.wifi->get(liveBox.id());
        REQUIRE(conn != nullptr);
        CHECK(conn->state() == SessionState::Live);
        CHECK(conn->server().ip == QStringLiteral("127.0.0.1"));
        REQUIRE(rig.store->remembered().size() == 1);
        CHECK(rig.store->remembered()[0].ip == QStringLiteral("127.0.0.1"));
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
        CHECK_FALSE(rig.store->facade()
                        .pins()
                        .pinnedFingerprint(QStringLiteral("192.168.1.50"))
                        .has_value());
        rig.wifi->disconnect(liveBox.id());
    }
}

TEST_CASE("P2 reverse pairing cancel guards: idle cancel is safe and in-flight abort writes no pin",
          "[wifi][custom][reverse][security]") {
    SECTION("cancelReversePairing while Idle leaves an unrelated idle connection untouched") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = pairingRequiredUnlessPin1234;

        const int customUdp = rig.server.udpPort;
        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("127.0.0.1"), rig.listener.port(), customUdp,
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; });
        REQUIRE(spinFor([&] { return result.has_value(); }));
        REQUIRE(result->pairingStarted);
        const QString targetId = QStringLiteral("wifi:127.0.0.1:%1").arg(customUdp);
        REQUIRE(rig.wifi->get(targetId) != nullptr);

        // Reverse pairing has not been started yet (Idle): cancel must be a pure no-op.
        REQUIRE(rig.wifi->reversePairingPhase() == ReversePairingPhase::Idle);
        rig.wifi->cancelReversePairing();
        CHECK(rig.wifi->get(targetId) != nullptr);
    }

    SECTION("cancelling reverse pairing before TLS handshake finishes writes NO unguarded pin") {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = pairingRequiredUnlessPin1234;

        DiscoveredServer target;
        target.name = QStringLiteral("Fresh Box");
        target.ip = QStringLiteral("127.0.0.1");
        target.httpPort = rig.listener.port();
        target.pairPort = rig.listener.port();
        target.udpPort = rig.server.udpPort;

        REQUIRE_FALSE(
            rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());

        // Start reverse pairing (queues async TLS connect) and IMMEDIATELY cancel before the
        // event loop completes the handshake.
        rig.wifi->requestReversePairing(target);
        rig.wifi->cancelReversePairing();

        // Spin briefly so the aborted TLS socket finishes tearing down on the event loop.
        spinFor([] { return false; }, 150);

        CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::Idle);
        CHECK(rig.listener.requests().empty());
        CHECK_FALSE(
            rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());
    }
}

TEST_CASE("P0 customTargetFor two-pass lookup: hostname resolving onto legacy IP-only Host B "
          "refuses before dialing without overwriting or deleting Host B",
          "[wifi][custom][hostname][security]") {
    const auto runCollisionCase = [](int hostAHttpPortOffset) {
        ManagerRig rig;
        REQUIRE(rig.listener.listening());
        rig.listener.respond = dish::test::grantingEverything;
        const QString fpB = certFingerprintOf(rig.listener.certDer());
        const QString fpA = QString(64, QLatin1Char('a'));
        const QString keyA = QString(64, QLatin1Char('1'));
        const QString keyB = QString(64, QLatin1Char('2'));
        REQUIRE(fpA != fpB);

        const int customUdp = rig.server.udpPort;
        // Host A is paired at 100.64.0.1 under "wifi:gaming-pc.ts.net:<customUdp>".
        DiscoveredServer hostA;
        hostA.name = QStringLiteral("Gaming PC");
        hostA.ip = QStringLiteral("100.64.0.1");
        hostA.hostname = QStringLiteral("gaming-pc.ts.net");
        hostA.httpPort = rig.listener.port() + hostAHttpPortOffset;
        hostA.pairPort = hostA.httpPort;
        hostA.udpPort = customUdp;
        const QString idA = hostA.id();
        REQUIRE(idA == QStringLiteral("wifi:gaming-pc.ts.net:%1").arg(customUdp));
        rig.store->remember(hostA);
        rig.store->setSharedKey(keyA, idA);
        rig.store->facade().pins().pin(QStringLiteral("100.64.0.1"), fpA);

        // Legacy IP-only Host B is paired at 127.0.0.1 under "wifi:127.0.0.1:<customUdp>"
        // (lexicographically BEFORE "wifi:gaming-pc.ts.net:<customUdp>" in QMap).
        DiscoveredServer hostB;
        hostB.name = QStringLiteral("Legacy Box B");
        hostB.ip = QStringLiteral("127.0.0.1");
        hostB.httpPort = rig.listener.port();
        hostB.pairPort = rig.listener.port();
        hostB.udpPort = customUdp;
        const QString idB = hostB.id();
        REQUIRE(idB == QStringLiteral("wifi:127.0.0.1:%1").arg(customUdp));
        REQUIRE(idB < idA);
        rig.store->remember(hostB);
        rig.store->setSharedKey(keyB, idB);
        rig.store->facade().pins().pin(QStringLiteral("127.0.0.1"), fpB);

        // DNS now resolves gaming-pc.ts.net -> 127.0.0.1 (Host B's IP).
        rig.wifi->setHostLookupForTest(
            [](const QString&, WifiConnectionManager::HostLookupCallback done) {
                done(QStringList{QStringLiteral("127.0.0.1")}, {});
            });

        std::optional<WifiConnectionManager::CustomConnectResult> result;
        rig.wifi->connectCustomAddress(
            QStringLiteral("gaming-pc.ts.net"), rig.listener.port(), customUdp,
            [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; });

        REQUIRE(spinFor([&] { return result.has_value(); }));
        CHECK_FALSE(result->ok);
        CHECK_FALSE(result->errorMessage.isEmpty());
        // Must refuse BEFORE dialing — zero bytes sent to Host B.
        CHECK(rig.listener.requests().empty());
        CHECK(rig.listener.bytesReceived() == 0);
        // Both Host A and legacy Host B rows, keys, and pins must survive intact.
        REQUIRE(rig.store->remembered().size() == 2);
        CHECK(rig.store->sharedKey(idA) == keyA);
        CHECK(rig.store->sharedKey(idB) == keyB);
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.1")) == fpA);
        CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == fpB);
        for (const auto& r : rig.store->remembered()) {
            if (r.id == idA) { CHECK(r.ip == QStringLiteral("100.64.0.1")); }
            if (r.id == idB) { CHECK(r.ip == QStringLiteral("127.0.0.1")); }
        }
    };

    SECTION("same httpPort: Pass 1 exact hostname match beats legacy IP-only row") {
        runCollisionCase(0);
    }

    SECTION("different httpPort: Pass 2 IP fallback refuses to clobber existing target hostname") {
        runCollisionCase(1);
    }
}

TEST_CASE("P1 onConnectPairReply: unpaired host auto-granted at new IP with fresh cert opens "
          "session without false IdentityChanged",
          "[wifi][custom][hostname]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;
    const QString realFp = certFingerprintOf(rig.listener.certDer());
    const QString staleOldFp = QString(64, QLatin1Char('f'));
    REQUIRE(staleOldFp != realFp);

    // Remembered host whose pairing key was previously cleared (unpaired), moved to a new IP with
    // a new certificate where the satellite grants pairing without a PIN.
    DiscoveredServer saved;
    saved.name = QStringLiteral("Reinstalled Box");
    saved.ip = QStringLiteral("100.64.0.91");
    saved.hostname = QStringLiteral("reinstalled.ts.net");
    saved.httpPort = rig.listener.port();
    saved.pairPort = rig.listener.port();
    saved.udpPort = rig.server.udpPort;
    const QString savedId = saved.id();
    rig.store->remember(saved);
    rig.store->facade().pins().pin(QStringLiteral("100.64.0.91"), staleOldFp);
    REQUIRE_FALSE(rig.store->sharedKey(savedId).has_value());

    rig.wifi->setHostLookupForTest(
        [](const QString&, WifiConnectionManager::HostLookupCallback done) {
            done(QStringList{QStringLiteral("127.0.0.1")}, {});
        });

    rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(savedId);
        return c != nullptr && c->state() == SessionState::Live;
    }));
    CHECK(rig.errors() == 0);
    CHECK(rig.store->remembered().size() == 1);
    CHECK(rig.store->remembered()[0].ip == QStringLiteral("127.0.0.1"));
    CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
    rig.wifi->disconnect(savedId);
}

TEST_CASE("P2 TLS-verified 401 on moved hostname refreshes live connection IP for follow-up Pair "
          "without mutating store before re-pairing succeeds",
          "[wifi][custom][hostname]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const QString realFp = certFingerprintOf(rig.listener.certDer());

    bool revoked = true;
    rig.listener.respond = [&](const SeenRequest& r) -> PairingAnswer {
        if (r.path == QStringLiteral("/api/connections") && revoked) {
            return PairingAnswer{401, QJsonObject{{QStringLiteral("error"), QStringLiteral("np")}}};
        }
        return pairingRequiredUnlessPin1234(r);
    };

    DiscoveredServer saved;
    saved.name = QStringLiteral("Revoked Rig");
    saved.ip = QStringLiteral("100.64.0.92");
    saved.hostname = QStringLiteral("revoked.ts.net");
    saved.httpPort = rig.listener.port();
    saved.pairPort = rig.listener.port();
    saved.udpPort = rig.server.udpPort;
    const QString savedId = saved.id();
    rig.store->remember(saved);
    rig.store->setSharedKey(dish::test::kFixtureSharedKey, savedId);
    rig.store->facade().pins().pin(QStringLiteral("100.64.0.92"), realFp);

    rig.wifi->setHostLookupForTest(
        [](const QString&, WifiConnectionManager::HostLookupCallback done) {
            done(QStringList{QStringLiteral("127.0.0.1")}, {});
        });

    rig.wifi->connectTo(saved, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(savedId);
        return c != nullptr && c->state() == SessionState::Stale;
    }));
    CHECK(rig.listener.seen(QStringLiteral("/api/connections")) == 1);
    CHECK_FALSE(rig.store->sharedKey(savedId).has_value());

    // Live connection record (and resolveKnownServer for the UI's "Pair" CTA) now points to the
    // TLS-verified new IP, while persisted store_ and pins_ stay untouched until re-pairing wins.
    const auto resolved = rig.wifi->resolveKnownServer(savedId);
    REQUIRE(resolved.has_value());
    CHECK(resolved->ip == QStringLiteral("127.0.0.1"));
    REQUIRE(rig.store->remembered().size() == 1);
    CHECK(rig.store->remembered()[0].ip == QStringLiteral("100.64.0.92"));
    CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.92")) == realFp);
    CHECK_FALSE(
        rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")).has_value());

    // Clicking "Pair" using resolveKnownServer(savedId) immediately reaches 127.0.0.1 and succeeds!
    revoked = false;
    rig.wifi->pairWithPin(*resolved, QStringLiteral("1234"));
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(savedId);
        return c != nullptr && c->state() == SessionState::Live;
    }));
    CHECK(rig.store->remembered()[0].ip == QStringLiteral("127.0.0.1"));
    CHECK(rig.store->facade().pins().pinnedFingerprint(QStringLiteral("127.0.0.1")) == realFp);
    CHECK_FALSE(
        rig.store->facade().pins().pinnedFingerprint(QStringLiteral("100.64.0.92")).has_value());
    rig.wifi->disconnect(savedId);
}

TEST_CASE("legacy satellite updateConnectionAddress sends DELETE /session and preserves attached "
          "slots across id migration",
          "[wifi][edit-address][d88]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    const int oldUdp = rig.server.udpPort;
    QUdpSocket newUdpSock;
    REQUIRE(newUdpSock.bind(QHostAddress::LocalHost, 0));
    const int newUdp = newUdpSock.localPort();
    REQUIRE(newUdp != oldUdp);

    // Legacy IP-only row (no machineId): changing UDP port migrates id to the new UDP port.
    DiscoveredServer legacy;
    legacy.name = QStringLiteral("Legacy Box");
    legacy.ip = QStringLiteral("127.0.0.1");
    legacy.httpPort = rig.listener.port();
    legacy.pairPort = rig.listener.port();
    legacy.udpPort = oldUdp;
    const QString oldId = legacy.id();
    REQUIRE(oldId == QStringLiteral("wifi:127.0.0.1:%1").arg(oldUdp));

    rig.store->remember(legacy);
    rig.store->setSharedKey(dish::test::kFixtureSharedKey, oldId);

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    // Mirror AppModel's connectionIdMigrated handler so hub_->bind(slot, newId) runs on migration.
    QObject::connect(rig.wifi.get(), &WifiConnectionManager::connectionIdMigrated, rig.wifi.get(),
                     [&hub](const QString& fromId, const QString& toId) {
                         const auto current = hub.bindings();
                         for (auto it = current.cbegin(); it != current.cend(); ++it) {
                             if (it.value() != fromId) { continue; }
                             hub.unbind(it.key());
                             hub.bind(it.key(), toId);
                         }
                     });

    rig.wifi->connectTo(legacy, ConnectIntent::UserInitiated);
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(oldId);
        return c != nullptr && c->state() == SessionState::Live;
    }));

    hub.bind(QStringLiteral("sdl:0"), oldId);
    REQUIRE(rig.wifi->get(oldId)->desiredDescriptors().size() == 1);

    const std::size_t reqBeforeEdit = rig.listener.requests().size();
    std::optional<WifiConnectionManager::EditAddressResult> editRes;
    rig.wifi->updateConnectionAddress(
        oldId, QStringLiteral("127.0.0.1"), rig.listener.port(), newUdp, QStringLiteral("Legacy 2"),
        [&](const WifiConnectionManager::EditAddressResult& r) { editRes = r; });

    REQUIRE(spinFor([&] { return editRes.has_value(); }));
    REQUIRE(editRes->ok);
    const QString newId = QStringLiteral("wifi:127.0.0.1:%1").arg(newUdp);
    CHECK(editRes->newId == newId);

    // Wait for BOTH DELETE /api/connections/c-1 AND the new PUT /api/connections to land.
    REQUIRE(spinFor([&] {
        auto* c = rig.wifi->get(newId);
        bool sawDelete = false;
        bool sawPutWithSlot = false;
        const auto& reqs = rig.listener.requests();
        for (std::size_t i = reqBeforeEdit; i < reqs.size(); ++i) {
            if (reqs[i].method == "DELETE" &&
                reqs[i].path == QStringLiteral("/api/connections/c-1")) {
                sawDelete = true;
            }
            if (reqs[i].method == "PUT" && reqs[i].path == QStringLiteral("/api/connections") &&
                reqs[i].body.value(QStringLiteral("controllers")).toArray().size() == 1) {
                sawPutWithSlot = true;
            }
        }
        return c != nullptr && c->state() == SessionState::Live && sawDelete && sawPutWithSlot;
    }));

    CHECK(hub.bindings().value(QStringLiteral("sdl:0")) == newId);
    auto* migratedConn = rig.wifi->get(newId);
    REQUIRE(migratedConn != nullptr);
    CHECK(migratedConn->desiredDescriptors().size() == 1);
    rig.wifi->disconnect(newId);
}
