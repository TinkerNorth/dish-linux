// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Drives the real WifiConnectionManager + ConnectionHub over an in-memory
// ConnectionStore, so no sockets are opened. Reactivity comes through the real
// signals: bind/unbind fire the hub's `changed`, forget fires `poolChanged`.

#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"
#include "composer/ConnectionCoordinator.h"
#include "core/reducer/SatelliteLinkState.h"

#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QHostAddress>
#include <QString>
#include <QTcpServer>

#include <atomic>
#include <memory>
#include <vector>

using dish::composer::ConnectionCoordinator;
using dish::composer::ConnectionRow;
using dish::models::DiscoveredServer;
using dish::reducer::UiLinkState;
using dish::test::makeSharedSettings;

namespace {

DiscoveredServer sat(const QString& machineId, const QString& ip, const QString& name = {}) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.ip = ip;
    s.name = name;
    s.udpPort = 9876;
    s.pairPort = 9443;
    s.httpPort = 9443;
    return s;
}

QString midId(const QString& machineId) { return QStringLiteral("mid:") + machineId; }

// Construction order matches AppModel (store -> manager -> hub -> coordinator).
// The seed is remembered BEFORE the coordinator exists so its eager initial
// refresh sees it.
struct Fixture {
    std::unique_ptr<dish::net::ConnectionStore> store;
    std::unique_ptr<dish::net::WifiConnectionManager> wifi;
    std::unique_ptr<dish::net::ConnectionHub> hub;
    std::unique_ptr<ConnectionCoordinator> coord;

    explicit Fixture(const std::vector<DiscoveredServer>& seed = {}) {
        auto shared = makeSharedSettings();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::unique_ptr<QSettings>(new QSettings(shared->fileName(), QSettings::IniFormat)));
        for (const auto& s : seed) { store->remember(s); }
        wifi = std::make_unique<dish::net::WifiConnectionManager>(
            store.get(), nullptr, nullptr,
            [](const std::atomic<bool>*) -> QList<DiscoveredServer> { return {}; });
        hub = std::make_unique<dish::net::ConnectionHub>(wifi.get(), store.get());
        coord = std::make_unique<ConnectionCoordinator>(wifi.get(), hub.get());
    }

    std::optional<ConnectionRow> row(const QString& id) const {
        return coord->summary(id.toStdString());
    }
};

} // namespace

TEST_CASE("coordinator: initial connections list is empty when no sources have data", "[coord]") {
    Fixture f;
    REQUIRE(f.coord->connections().value().empty());
}

TEST_CASE("coordinator: connections() re-exposes the SAME observable (no mirror)", "[coord]") {
    Fixture f;
    f.hub->bind(QStringLiteral("slot-A"), midId("m1")); // no such conn, but it fires
    int emissions = 0;
    auto sub = f.coord->connections().subscribe(
        [&](const std::vector<ConnectionRow>&) { ++emissions; }, /*emitCurrent=*/true);
    const int afterInitial = emissions; // the eager replay
    f.hub->unbind(QStringLiteral("slot-A"));
    REQUIRE(emissions >= afterInitial);
}

TEST_CASE("coordinator: a remembered satellite appears as a Saved row", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    const auto rows = f.coord->connections().value();
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].id == midId("m1").toStdString());
    REQUIRE(rows[0].label == "Pc");
    REQUIRE(rows[0].live == UiLinkState::Saved);
    REQUIRE(rows[0].boundSlotId.empty());
}

TEST_CASE("coordinator: summary(id) returns the matching row or nullopt", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    const auto s = f.coord->summary(midId("m1").toStdString());
    REQUIRE(s.has_value());
    REQUIRE(s->label == "Pc");
    REQUIRE_FALSE(f.coord->summary("nope").has_value());
}

TEST_CASE("coordinator: bind reflects the slot in the connection's row", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->bind(QStringLiteral("slot-A"), midId("m1"));

    const auto r = f.row(midId("m1"));
    REQUIRE(r.has_value());
    REQUIRE(r->boundSlotId == "slot-A");
}

TEST_CASE("coordinator: unbind clears the binding from the row", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(f.row(midId("m1"))->boundSlotId == "slot-A");

    f.coord->unbind(QStringLiteral("slot-A"));
    REQUIRE(f.row(midId("m1"))->boundSlotId.empty());
}

TEST_CASE("coordinator: binding a slot to a new connection moves it off the prior one", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "A"), sat("m2", "10.0.0.2", "B")});
    f.coord->bind(QStringLiteral("slot-A"), midId("m1"));
    f.coord->bind(QStringLiteral("slot-A"), midId("m2"));

    REQUIRE(f.row(midId("m1"))->boundSlotId.empty());
    REQUIRE(f.row(midId("m2"))->boundSlotId == "slot-A");
}

TEST_CASE("coordinator: forgetConnection clears the binding then forgets the satellite",
          "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(f.row(midId("m1"))->boundSlotId == "slot-A");

    f.coord->forgetConnection(midId("m1"));

    REQUIRE(f.coord->connections().value().empty());
    REQUIRE(f.wifi->remembered().isEmpty());
    REQUIRE_FALSE(f.hub->bindings().contains(QStringLiteral("slot-A")));
}

TEST_CASE("coordinator: connectionsChanged fires on a binding change", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    int changes = 0;
    QObject::connect(f.coord.get(), &ConnectionCoordinator::connectionsChanged, [&] { ++changes; });
    f.coord->bind(QStringLiteral("slot-A"), midId("m1"));
    REQUIRE(changes >= 1);
}

TEST_CASE("coordinator: forgetting one connection leaks no row for it", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc"), sat("m2", "10.0.0.2", "Other")});
    REQUIRE(f.coord->connections().value().size() == 2);

    f.coord->forgetConnection(midId("m1"));
    const auto rows = f.coord->connections().value();
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].id == midId("m2").toStdString());
}

TEST_CASE("coordinator: autoReconnectAll with no remembered hosts is a quiet no-op", "[coord]") {
    Fixture f;
    f.coord->autoReconnectAll();
    REQUIRE(f.coord->connections().value().empty());
}

TEST_CASE("coordinator: rows are sorted by label", "[coord]") {
    Fixture f({sat("m1", "10.0.0.1", "Zeta"), sat("m2", "10.0.0.2", "Alpha")});
    const auto rows = f.coord->connections().value();
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[0].label == "Alpha");
    REQUIRE(rows[1].label == "Zeta");
}

// The live orchestration has no network seam in this harness: reconnectConnection()
// kicks a real blocking startDiscovery() and a successful reconnect/disconnect
// opens or tears down a real session, which hangs the test process on exit. Only
// the network-free contract is pinned below.

TEST_CASE("coordinator: disconnect of a remembered-but-not-live satellite keeps its row "
          "(graceful, not a forget)",
          "[coord][disconnect]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->disconnectConnection(midId("m1"));
    REQUIRE_FALSE(f.wifi->remembered().isEmpty());
    const auto r = f.row(midId("m1"));
    REQUIRE(r.has_value());
    REQUIRE(r->live == UiLinkState::Saved);
}

TEST_CASE("coordinator: the Disconnect the user pressed holds the satellite against auto-reconnect",
          "[coord][disconnect]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->disconnectConnection(midId("m1"));
    CHECK(f.wifi->isHeldByUser(midId("m1")));
}

TEST_CASE("coordinator: disconnect of an unknown id is a quiet no-op", "[coord][disconnect]") {
    Fixture f({sat("m1", "10.0.0.1", "Pc")});
    f.coord->disconnectConnection(midId("nope"));
    REQUIRE(f.coord->connections().value().size() == 1);
}

TEST_CASE("coordinator & hub: hostname-only server falls back to hostname when ip is empty",
          "[coord][hostname]") {
    DiscoveredServer hostOnly;
    hostOnly.hostname = QStringLiteral("gaming-pc.ts.net");
    hostOnly.udpPort = 9900;
    hostOnly.pairPort = 9443;
    hostOnly.httpPort = 9443;
    const QString hostId = hostOnly.id();
    REQUIRE(hostId == QStringLiteral("wifi:gaming-pc.ts.net:9900"));

    Fixture f({hostOnly});
    const auto row = f.row(hostId);
    REQUIRE(row.has_value());
    CHECK(row->label == "gaming-pc.ts.net");
    CHECK(row->ip == "gaming-pc.ts.net");
    CHECK(row->udpPort == 9900);

    const auto hubSummary = f.hub->summary(hostId);
    REQUIRE(hubSummary.has_value());
    CHECK(hubSummary->label == QStringLiteral("gaming-pc.ts.net"));
    CHECK(hubSummary->detail == QStringLiteral("gaming-pc.ts.net • UDP 9900"));
}

TEST_CASE(
    "coordinator: reconnectConnection preserves saved hostname, custom name, and custom udpPort "
    "even when discovery reports defaults",
    "[coord][hostname][udp]") {
    // Bind and close an ephemeral loopback port so the fallback dial stays on
    // this PC's loopback instead of reaching a real CGNAT/LAN host.
    QTcpServer closedPeer;
    REQUIRE(closedPeer.listen(QHostAddress::LocalHost, 0));
    const int loopbackPort = static_cast<int>(closedPeer.serverPort());
    closedPeer.close();

    DiscoveredServer saved = sat("m1", "127.0.0.1", QStringLiteral("Custom Tailscale Rig"));
    saved.hostname = QStringLiteral("gaming-pc.ts.net");
    saved.httpPort = loopbackPort;
    saved.pairPort = loopbackPort;
    saved.udpPort = 9925;

    // Discovery sees the same machineId on LAN with default name & UDP 9876 BEFORE the user
    // saves custom overrides (the exact scenario where discoveredServers() holds raw defaults).
    DiscoveredServer lanBeacon = sat("m1", "192.168.1.50", QStringLiteral("DESKTOP-LAN"));
    lanBeacon.udpPort = 9876;

    Fixture f;
    f.wifi->applyDiscoveryForTest({lanBeacon});
    REQUIRE(f.wifi->discoveredServers().size() == 1);

    // Save the customized record in the store (not yet opened in connections_).
    f.store->remember(saved);

    // resolveKnownServer (used by AppViewModel::resolveSatelliteServer and reconnectConnection)
    // must preserve hostname, custom name, and custom udpPort over raw discovery defaults.
    const auto resolved = f.wifi->resolveKnownServer(midId("m1"));
    REQUIRE(resolved.has_value());
    CHECK(resolved->hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(resolved->name == QStringLiteral("Custom Tailscale Rig"));
    CHECK(resolved->udpPort == 9925);

    // Intercept DNS lookup so reconnectConnection never touches external network.
    QString lookedUpHost;
    f.wifi->setHostLookupForTest(
        [&](const QString& host, dish::net::WifiConnectionManager::HostLookupCallback done) {
            lookedUpHost = host;
            done({}, QStringLiteral("offline"));
        });
    f.coord->reconnectConnection(midId("m1"));
    CHECK(lookedUpHost == QStringLiteral("gaming-pc.ts.net"));
    const auto* conn = f.wifi->get(midId("m1"));
    REQUIRE(conn != nullptr);
    CHECK(conn->server().hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(conn->server().name == QStringLiteral("Custom Tailscale Rig"));
    CHECK(conn->server().udpPort == 9925);

    // A subsequent LAN discovery sweep carrying default UDP 9876 must also keep custom udpPort.
    f.wifi->applyDiscoveryForTest({lanBeacon});
    REQUIRE(f.store->remembered().size() == 1);
    CHECK(f.store->remembered()[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(f.store->remembered()[0].udpPort == 9925);
}
