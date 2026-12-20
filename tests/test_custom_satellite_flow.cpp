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

    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("gaming-pc.ts.net"), rig.listener.port(), 9911,
        [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
        QStringLiteral("Tailscale Rig"));

    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    CHECK_FALSE(result->pairingStarted);

    const QString expectedId = QStringLiteral("wifi:gaming-pc.ts.net:9911");
    auto* conn = rig.wifi->get(expectedId);
    REQUIRE(conn != nullptr);
    CHECK(conn->state() == SessionState::Live);
    CHECK(conn->server().ip == QStringLiteral("127.0.0.1"));
    CHECK(conn->server().hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(conn->server().name == QStringLiteral("Tailscale Rig"));
    CHECK(conn->server().udpPort == 9911);
    CHECK(conn->server().httpPort == rig.listener.port());

    const auto remembered = rig.store->remembered();
    REQUIRE(remembered.size() == 1);
    CHECK(remembered[0].id == expectedId);
    CHECK(remembered[0].ip == QStringLiteral("127.0.0.1"));
    CHECK(remembered[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(remembered[0].name == QStringLiteral("Tailscale Rig"));
    CHECK(remembered[0].udpPort == 9911);

    rig.wifi->disconnect(expectedId);
}

TEST_CASE("custom satellite: cancelling pairing drops the transient ghost row and unguarded pin",
          "[wifi][custom][ghost]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = pairingRequiredUnlessPin1234;

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    ConnectionCoordinator coord(rig.wifi.get(), &hub);

    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), rig.listener.port(), 9912,
        [&](const WifiConnectionManager::CustomConnectResult& r) { result = r; },
        QStringLiteral("Temp Box"));

    REQUIRE(spinFor([&] { return result.has_value(); }));
    REQUIRE(result->ok);
    REQUIRE(result->pairingStarted);
    REQUIRE(rig.events.size() == 1);
    REQUIRE(rig.events.front().kind == ConnectionEventKind::PairingRequired);

    const DiscoveredServer pairingTarget = rig.events.front().server;
    const QString targetId = pairingTarget.id();
    REQUIRE(targetId == QStringLiteral("wifi:127.0.0.1:9912"));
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

    std::optional<WifiConnectionManager::CustomConnectResult> result;
    rig.wifi->connectCustomAddress(
        QStringLiteral("127.0.0.1"), rig.listener.port(), 9914,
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
    CHECK(rig.store->remembered()[0].udpPort == 9914);

    rig.wifi->disconnect(targetId);
}

TEST_CASE("custom satellite: hostname reconnect re-resolves IP and migrates TLS pin before dialing",
          "[wifi][custom][hostname]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.listener.respond = dish::test::grantingEverything;

    // Seed a remembered host whose old Tailscale IP is stale, with the real listener's cert
    // pinned under the old IP.
    DiscoveredServer saved;
    saved.name = QStringLiteral("Tailscale Desktop");
    saved.ip = QStringLiteral("100.64.0.55");
    saved.hostname = QStringLiteral("gaming-pc.ts.net");
    saved.httpPort = rig.listener.port();
    saved.pairPort = rig.listener.port();
    saved.udpPort = 9915;
    const QString savedId = saved.id();
    REQUIRE(savedId == QStringLiteral("wifi:gaming-pc.ts.net:9915"));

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
    CHECK(conn->server().udpPort == 9915);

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
        saved.udpPort = 9916;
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
        saved.udpPort = 9917;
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
    }
}
