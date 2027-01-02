// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// End-to-end SatelliteTrust invariants across WifiConnectionManager, ConnectionHub,
// ConnectionCoordinator, and ConnectionsViewModel:
//   - Remembered-without-key (NotPaired) stays in "Found on network" both online and offline,
//     never jumps into "Paired", and is never silently dialled by autoReconnectAll.
//   - A terminal 401 (NOT_PAIRED / BAD_PROOF) flips trust to Refused before markStale() notifies,
//     persists refusal across restart, and stays in "Paired" as Stale ("Needs pairing") without
//     flickering through Ready.
//   - A silent reconnect failure on a Paired satellite stays Paired (retrying) and never flips to
//     "Needs pairing".
//   - Re-pairing a Refused satellite restores trust to Paired and clears refusal.

#include "ManagerRig.h"
#include "Network/ConnectionHub.h"
#include "composer/ConnectionCoordinator.h"
#include "qml/ConnectionsViewModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonObject>
#include <QString>
#include <QTcpServer>
#include <QVariantMap>

#include <atomic>
#include <memory>
#include <vector>

using dish::composer::ConnectionCoordinator;
using dish::net::ConnectIntent;
using dish::net::ConnectionHub;
using dish::qml::ConnectionListModel;
using dish::qml::ConnectionsViewModel;
using dish::reducer::SatelliteTrust;
using dish::reducer::UiLinkState;
using dish::test::grantingEverything;
using dish::test::kFixtureSharedKey;
using dish::test::ManagerRig;
using dish::test::PairingAnswer;
using dish::test::SeenRequest;
using dish::test::settle;
using dish::test::spinFor;

namespace {

std::unique_ptr<ConnectionsViewModel> makeViewModel(dish::net::WifiConnectionManager* wifi,
                                                    ConnectionCoordinator* coordinator) {
    ConnectionsViewModel::Deps deps;
    deps.wifi = wifi;
    deps.coordinator = coordinator;
    auto vm = std::make_unique<ConnectionsViewModel>(std::move(deps));
    vm->onConnectionsChanged();
    return vm;
}

QVariantMap findById(const QVariantList& list, const QString& id) {
    for (const QVariant& item : list) {
        const QVariantMap map = item.toMap();
        if (map.value(QStringLiteral("id")).toString() == id) { return map; }
    }
    return {};
}

} // namespace

TEST_CASE("remembered satellite without a key stays in Found on network both offline and online",
          "[trust][connections]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const QString id = rig.server.id();

    // Remember the satellite on disk with NO pairing key (e.g. restored config without keyring).
    rig.store->remember(rig.server);
    REQUIRE(rig.wifi->trust(id) == SatelliteTrust::NotPaired);

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    ConnectionCoordinator coordinator(rig.wifi.get(), &hub);
    auto vm = makeViewModel(rig.wifi.get(), &coordinator);

    // Offline remembered-without-key: NOT in Paired, visible in Found on network as offline.
    CHECK(vm->connectionModel()->count() == 0);
    CHECK(vm->savedConnectionCards(false).isEmpty());
    const QVariantMap offlineEntry = findById(vm->discoveredServers(), id);
    REQUIRE_FALSE(offlineEntry.isEmpty());
    CHECK(offlineEntry.value(QStringLiteral("remembered")).toBool());
    CHECK_FALSE(offlineEntry.value(QStringLiteral("discovered")).toBool());

    const auto hubSummaryOffline = hub.summary(id);
    REQUIRE(hubSummaryOffline.has_value());
    CHECK(hubSummaryOffline->trust == SatelliteTrust::NotPaired);
    CHECK(hubSummaryOffline->live == UiLinkState::Saved);

    // Background autoReconnectAll must NOT dial an unpaired remembered satellite.
    rig.wifi->autoReconnectAll();
    settle(150);
    CHECK(rig.listener.requests().empty());
    CHECK(vm->connectionModel()->count() == 0);

    // Now the satellite is discovered on the LAN: still stays in Found on network (online),
    // never jumps into Paired.
    std::atomic<bool> announce{true};
    ManagerRig rigOnline;
    REQUIRE(rigOnline.listener.listening());
    const QString onlineId = rigOnline.server.id();
    rigOnline.store->remember(rigOnline.server);
    auto discoveryWifi = std::make_unique<dish::net::WifiConnectionManager>(
        rigOnline.store.get(), nullptr, nullptr,
        [server = rigOnline.server, &announce](const std::atomic<bool>*) {
            QList<dish::models::DiscoveredServer> out;
            if (announce.load()) { out.append(server); }
            return out;
        });
    ConnectionHub hubOnline(discoveryWifi.get(), rigOnline.store.get());
    ConnectionCoordinator coordOnline(discoveryWifi.get(), &hubOnline);
    auto vmOnline = makeViewModel(discoveryWifi.get(), &coordOnline);

    discoveryWifi->startDiscovery();
    REQUIRE(spinFor([&] { return !discoveryWifi->isScanning(); }, 5000));
    CHECK(vmOnline->connectionModel()->count() == 0);
    const QVariantMap seenEntry = findById(vmOnline->discoveredServers(), onlineId);
    REQUIRE_FALSE(seenEntry.isEmpty());
    CHECK(seenEntry.value(QStringLiteral("discovered")).toBool());
    CHECK(seenEntry.value(QStringLiteral("remembered")).toBool());
    const auto hubSeen = hubOnline.summary(onlineId);
    REQUIRE(hubSeen.has_value());
    CHECK(hubSeen->trust == SatelliteTrust::NotPaired);
    CHECK(hubSeen->live == UiLinkState::Found);

    // Leaves the LAN again (past discovery grace misses): stays in Found on network as offline,
    // still never jumps sections.
    announce.store(false);
    for (int miss = 0; miss < 4 && !discoveryWifi->discoveredServers().isEmpty(); ++miss) {
        discoveryWifi->startDiscovery();
        REQUIRE(spinFor([&] { return !discoveryWifi->isScanning(); }, 5000));
    }
    REQUIRE(discoveryWifi->discoveredServers().isEmpty());
    CHECK(vmOnline->connectionModel()->count() == 0);
    const QVariantMap goneEntry = findById(vmOnline->discoveredServers(), onlineId);
    REQUIRE_FALSE(goneEntry.isEmpty());
    CHECK_FALSE(goneEntry.value(QStringLiteral("discovered")).toBool());
    CHECK(goneEntry.value(QStringLiteral("remembered")).toBool());
}

TEST_CASE("terminal 401 flips trust to Refused without flickering through Ready and persists",
          "[trust][connections]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const QString id = rig.server.id();

    rig.store->remember(rig.server);
    rig.store->setSharedKey(kFixtureSharedKey, id);
    REQUIRE(rig.wifi->trust(id) == SatelliteTrust::Paired);

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    ConnectionCoordinator coordinator(rig.wifi.get(), &hub);
    auto vm = makeViewModel(rig.wifi.get(), &coordinator);
    REQUIRE(vm->connectionModel()->count() == 1);

    // Record every linkState observed on the coordinator during the 401 transition.
    std::vector<UiLinkState> observedStates;
    const auto sub = coordinator.connections().subscribe(
        [&](const std::vector<dish::composer::ConnectionRow>& rows) {
            for (const auto& r : rows) {
                if (r.id == id.toStdString()) { observedStates.push_back(r.live); }
            }
        },
        /*emitCurrent=*/false);

    rig.listener.respond = [](const SeenRequest&) {
        return PairingAnswer{401,
                             QJsonObject{{QStringLiteral("error"), QStringLiteral("NOT_PAIRED")}}};
    };

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor([&] { return rig.wifi->trust(id) == SatelliteTrust::Refused; }, 5000));

    // Must land in Stale ("Needs pairing") and NEVER pass through Ready after refusal.
    CHECK(rig.wifi->trust(id) == SatelliteTrust::Refused);
    REQUIRE(vm->connectionModel()->count() == 1);
    CHECK(vm->connectionModel()
              ->data(vm->connectionModel()->index(0), ConnectionListModel::TrustRole)
              .toString() == QStringLiteral("refused"));
    CHECK(vm->connectionModel()
              ->data(vm->connectionModel()->index(0), ConnectionListModel::LinkStateRole)
              .toString() == QStringLiteral("stale"));
    REQUIRE_FALSE(observedStates.empty());
    CHECK(observedStates.back() == UiLinkState::Stale);
    for (const UiLinkState state : observedStates) { CHECK(state != UiLinkState::Ready); }

    // Refusal persists across restart on the same QSettings file.
    dish::net::ConnectionStore reopenedStore(
        std::unique_ptr<QSettings>(new QSettings(rig.shared->fileName(), QSettings::IniFormat)));
    CHECK(reopenedStore.isKeyRefused(id));
    CHECK_FALSE(reopenedStore.sharedKey(id).has_value());

    // Auto-reconnect does NOT hammer a refused satellite.
    const std::size_t before = rig.listener.requests().size();
    rig.wifi->autoReconnectAll();
    settle(150);
    CHECK(rig.listener.requests().size() == before);

    // Re-pairing restores Paired trust and clears the refusal marker.
    rig.listener.respond = grantingEverything;
    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(spinFor(
        [&] {
            const auto* c = rig.wifi->get(id);
            return c != nullptr && c->state() == dish::net::SessionState::Live;
        },
        5000));
    CHECK(rig.wifi->trust(id) == SatelliteTrust::Paired);
    CHECK_FALSE(rig.store->isKeyRefused(id));
    rig.wifi->disconnect(id);
}

TEST_CASE("silent reconnect failure on a paired satellite keeps Paired trust and sets retrying",
          "[trust][connections]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    const QString id = rig.server.id();

    // Point at a closed ephemeral loopback port so connect fails immediately with Refused.
    QTcpServer closed;
    REQUIRE(closed.listen(QHostAddress::LocalHost, 0));
    const int closedPort = closed.serverPort();
    closed.close();

    rig.server.httpPort = closedPort;
    rig.server.pairPort = closedPort;
    rig.store->remember(rig.server);
    rig.store->setSharedKey(kFixtureSharedKey, id);

    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    ConnectionCoordinator coordinator(rig.wifi.get(), &hub);

    rig.wifi->connectTo(rig.server, ConnectIntent::AutoReconnect);
    REQUIRE(spinFor(
        [&] {
            const auto row = coordinator.summary(id.toStdString());
            return row.has_value() && row->retrying;
        },
        5000));

    const auto row = coordinator.summary(id.toStdString());
    REQUIRE(row.has_value());
    CHECK(row->trust == SatelliteTrust::Paired);
    CHECK(row->live == UiLinkState::Saved);
    CHECK(row->retrying);
    CHECK_FALSE(rig.store->isKeyRefused(id));

    rig.wifi->disconnect(id);
}
