// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A satellite is keyed on DiscoveredServer::id(): "mid:<machineId>" when the
// beacon carries one, else the legacy "wifi:<ip>:<udpPort>".

#include "repository/ConnectionStore.h"

#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

using dish::models::DiscoveredServer;
using dish::repository::ConnectionStore;
using dish::test::makeSharedSettings;

namespace {

DiscoveredServer server(const QString& machineId, const QString& ip,
                        const QString& name = QStringLiteral("Pc"), int udpPort = 9876,
                        int pairPort = 9443, int httpPort = 9443) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.ip = ip;
    s.name = name;
    s.udpPort = udpPort;
    s.pairPort = pairPort;
    s.httpPort = httpPort;
    return s;
}

QString midId(const QString& machineId) { return QStringLiteral("mid:") + machineId; }
QString legacyId(const QString& ip, int udpPort = 9876) {
    return QStringLiteral("wifi:%1:%2").arg(ip).arg(udpPort);
}

const QString kKeyAA = QString(64, QLatin1Char('a'));
const QString kKeyBB = QString(64, QLatin1Char('b'));

} // namespace

TEST_CASE("same machine at a new IP stays one row under the stable id", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m1", "10.0.0.99"));
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].ip == QStringLiteral("10.0.0.99"));
}

TEST_CASE("two different machines stay two rows", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m2", "10.0.0.5"));
    CHECK(store.remembered().size() == 2);
}

TEST_CASE("the pairing key is keyed on the stable id and dies with forget", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.forgetSatellite(midId("m1"));
    CHECK_FALSE(store.satelliteSharedKey(midId("m1")).has_value());
    CHECK(store.remembered().isEmpty());
}

TEST_CASE("an identity upgrade migrates the legacy row's key without a re-pair", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5")); // legacy row, no machineId
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyAA);
    store.rememberSatellite(server("m1", "10.0.0.5")); // same box, now with a machineId
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("an identity upgrade keeps the stable row's own key and purges the legacy", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5"));
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyBB);
    store.setSatelliteSharedKey(midId("m1"), kKeyAA); // stable row already has its own key
    store.rememberSatellite(server("m1", "10.0.0.5"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("a beacon without a machineId refreshes a known stable row, no ghost", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("Old")));
    store.rememberSatellite(server("", "10.0.0.5", QStringLiteral("New")));
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].name == QStringLiteral("New"));
}

TEST_CASE("a scan re-points a remembered satellite at its current address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].ip == QStringLiteral("10.0.0.99"));
}

TEST_CASE("a scan refreshes the name and ports alongside the address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("Old")));
    store.refreshFromDiscovery(
        {server("m1", "10.0.0.5", QStringLiteral("Renamed"), 9876, 9444, 9445)});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == QStringLiteral("Renamed"));
    CHECK(rows[0].pairPort == 9444);
    CHECK(rows[0].httpPort == 9445);
}

TEST_CASE("a scan never adds an un-remembered satellite", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("m2", "10.0.0.6")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
}

TEST_CASE("a beacon without a machineId never re-points a row", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].ip == QStringLiteral("10.0.0.5"));
}

TEST_CASE("a scan upgrades a legacy row to a stable id and carries the key", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5")); // legacy
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyAA);
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("a scan refreshes only the rows it saw", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m2", "10.0.0.6"));
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 2);
    QString m1Ip, m2Ip;
    for (const auto& r : rows) {
        if (r.id == midId("m1")) { m1Ip = r.ip; }
        if (r.id == midId("m2")) { m2Ip = r.ip; }
    }
    CHECK(m1Ip == QStringLiteral("10.0.0.99"));
    CHECK(m2Ip == QStringLiteral("10.0.0.6"));
}

TEST_CASE("an unchanged scan leaves the row identical", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    const auto before = store.remembered();
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    const auto after = store.remembered();
    REQUIRE(before.size() == 1);
    REQUIRE(after.size() == 1);
    CHECK(before[0] == after[0]);
}

// The pin is keyed by IP, so an address change has to migrate it.

TEST_CASE("the cert pin follows the box to a new address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.99") == QStringLiteral("fp-original"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("a pin already trusted at the new address is not overwritten", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-old-box");
    store.pins().pin("10.0.0.99", "fp-new-box");
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.99") == QStringLiteral("fp-new-box"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("an unchanged address leaves the pin alone", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-original"));
}

TEST_CASE("remembering a session at a new address migrates the pin", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.rememberSatellite(server("m1", "10.0.0.42"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.42") == QStringLiteral("fp-original"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("forget drops the cert pin with the row and the key", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.pins().pin("10.0.0.5", "fp-original");
    store.forgetSatellite(midId("m1"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
    CHECK_FALSE(store.satelliteSharedKey(midId("m1")).has_value());
    CHECK(store.remembered().isEmpty());
}

TEST_CASE("forget of an unknown id leaves other pins alone", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.forgetSatellite(midId("other"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-original"));
    CHECK(store.remembered().size() == 1);
}

TEST_CASE("persisted hostname survives discovery refresh, legacy upgrade, and IP migration",
          "[cstore][hostname]") {
    ConnectionStore store(makeSharedSettings());
    auto manual = server("", "100.80.1.2", QStringLiteral("Tailscale Rig"), 9900);
    manual.hostname = QStringLiteral("gaming-pc.ts.net");
    const QString hostId = manual.id();
    REQUIRE(hostId == QStringLiteral("wifi:gaming-pc.ts.net:9900"));

    store.rememberSatellite(manual);
    store.setSatelliteSharedKey(hostId, kKeyAA);
    store.pins().pin("100.80.1.2", "fp-tailscale");

    // Hostname re-resolves to a new IP: identity, key, and cert pin stay intact.
    auto moved = manual;
    moved.ip = QStringLiteral("100.80.1.99");
    store.rememberSatellite(moved);
    {
        const auto rows = store.remembered();
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].id == hostId);
        CHECK(rows[0].ip == QStringLiteral("100.80.1.99"));
        CHECK(rows[0].hostname == QStringLiteral("gaming-pc.ts.net"));
        CHECK(store.satelliteSharedKey(hostId) == kKeyAA);
        CHECK(store.pins().pinnedFingerprint("100.80.1.99") == QStringLiteral("fp-tailscale"));
        CHECK_FALSE(store.pins().pinnedFingerprint("100.80.1.2").has_value());
    }

    // Later LAN discovery of the same box upgrades to mid:<machineId> and preserves hostname.
    store.refreshFromDiscovery(
        {server("m1", "100.80.1.99", QStringLiteral("Tailscale Rig"), 9900)});
    {
        const auto rows = store.remembered();
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].id == midId("m1"));
        CHECK(rows[0].hostname == QStringLiteral("gaming-pc.ts.net"));
        CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
        CHECK_FALSE(store.satelliteSharedKey(hostId).has_value());
    }

    // Subsequent beacon without hostname must not wipe the saved hostname.
    store.refreshFromDiscovery(
        {server("m1", "100.80.1.100", QStringLiteral("Tailscale Rig"), 9900)});
    {
        const auto rows = store.remembered();
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].ip == QStringLiteral("100.80.1.100"));
        CHECK(rows[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    }
}

TEST_CASE("shared-IP sibling cert pins survive address migration and forget",
          "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "100.64.0.10", QStringLiteral("Rig A"), 9876));
    store.rememberSatellite(server("m2", "100.64.0.10", QStringLiteral("Rig B"), 9877));
    store.pins().pin("100.64.0.10", "fp-shared");

    // Moving m1 to a new IP must NOT destroy 100.64.0.10's pin while m2 still uses it.
    store.rememberSatellite(server("m1", "100.64.0.20", QStringLiteral("Rig A"), 9876));
    CHECK(store.pins().pinnedFingerprint("100.64.0.20") == QStringLiteral("fp-shared"));
    CHECK(store.pins().pinnedFingerprint("100.64.0.10") == QStringLiteral("fp-shared"));

    // Add a third satellite m3 sharing 100.64.0.20; forgetting m1 preserves 100.64.0.20 for m3.
    store.rememberSatellite(server("m3", "100.64.0.20", QStringLiteral("Rig C"), 9878));
    store.forgetSatellite(midId("m1"));
    CHECK(store.pins().pinnedFingerprint("100.64.0.20") == QStringLiteral("fp-shared"));

    // Forgetting the last satellite at 100.64.0.20 drops its pin cleanly.
    store.forgetSatellite(midId("m3"));
    CHECK_FALSE(store.pins().pinnedFingerprint("100.64.0.20").has_value());
    CHECK(store.pins().pinnedFingerprint("100.64.0.10") == QStringLiteral("fp-shared"));
}

TEST_CASE(
    "refreshFromDiscovery refuses to re-point a pinned box onto another box's conflicting pin",
    "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "100.64.0.1", QStringLiteral("Host A")));
    store.rememberSatellite(server("m2", "100.64.0.2", QStringLiteral("Host B")));
    store.pins().pin("100.64.0.1", "fp-host-a");
    store.pins().pin("100.64.0.2", "fp-host-b");

    // Spoofed beacon claims m1 moved onto m2's IP: must be ignored so fp-host-a is not destroyed.
    store.refreshFromDiscovery({server("m1", "100.64.0.2", QStringLiteral("Spoofed"))});
    CHECK(store.pins().pinnedFingerprint("100.64.0.1") == QStringLiteral("fp-host-a"));
    CHECK(store.pins().pinnedFingerprint("100.64.0.2") == QStringLiteral("fp-host-b"));
    for (const auto& r : store.remembered()) {
        if (r.id == midId("m1")) { CHECK(r.ip == QStringLiteral("100.64.0.1")); }
    }
}

TEST_CASE("upgradeLegacyIpRow migrates IP-only key cleanly and leaves distinct hostnames untouched",
          "[cstore][hostname]") {
    ConnectionStore store(makeSharedSettings());
    const auto legacy = server("", "100.80.1.2", QStringLiteral("100.80.1.2"), 9876);
    const QString oldId = legacy.id();
    REQUIRE(oldId == QStringLiteral("wifi:100.80.1.2:9876"));
    store.rememberSatellite(legacy);
    store.setSatelliteSharedKey(oldId, kKeyAA);

    auto distinct = server("", "100.80.1.2", QStringLiteral("Other"), 9876);
    distinct.hostname = QStringLiteral("other.ts.net");
    store.rememberSatellite(distinct);
    store.setSatelliteSharedKey(distinct.id(), kKeyBB);

    // Remembered both (distinct hostname did not steal the legacy row automatically when we check
    // upgradeLegacyIpRow explicitly below on a fresh store).
    ConnectionStore store2(makeSharedSettings());
    store2.rememberSatellite(legacy);
    store2.setSatelliteSharedKey(oldId, kKeyAA);
    auto upgraded = legacy;
    upgraded.hostname = QStringLiteral("gaming-pc.ts.net");
    upgraded.name = QStringLiteral("Gaming PC");
    store2.upgradeLegacyIpRow(oldId, upgraded);
    const auto rows = store2.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == QStringLiteral("wifi:gaming-pc.ts.net:9876"));
    CHECK(rows[0].hostname == QStringLiteral("gaming-pc.ts.net"));
    CHECK(store2.satelliteSharedKey(upgraded.id()) == kKeyAA);
    CHECK_FALSE(store2.satelliteSharedKey(oldId).has_value());

    // Distinct non-empty hostname rows must NOT be collapsed when another hostname is saved.
    store2.rememberSatellite(distinct);
    store2.setSatelliteSharedKey(distinct.id(), kKeyBB);
    CHECK(store2.remembered().size() == 2);
    CHECK(store2.satelliteSharedKey(upgraded.id()) == kKeyAA);
    CHECK(store2.satelliteSharedKey(distinct.id()) == kKeyBB);
}

TEST_CASE("upgradeLegacyIpRow refuses to overwrite an existing target row or delete a colliding "
          "legacy sibling",
          "[cstore][hostname][security]") {
    ConnectionStore store(makeSharedSettings());
    auto hostA = server("", "100.64.0.1", QStringLiteral("Host A"), 9876);
    hostA.hostname = QStringLiteral("gaming-pc.ts.net");
    const QString idA = hostA.id();
    REQUIRE(idA == QStringLiteral("wifi:gaming-pc.ts.net:9876"));
    store.rememberSatellite(hostA);
    store.setSatelliteSharedKey(idA, kKeyAA);

    const auto hostB = server("", "100.64.0.2", QStringLiteral("100.64.0.2"), 9876);
    const QString idB = hostB.id();
    REQUIRE(idB == QStringLiteral("wifi:100.64.0.2:9876"));
    store.rememberSatellite(hostB);
    store.setSatelliteSharedKey(idB, kKeyBB);

    auto colliding = hostB;
    colliding.hostname = QStringLiteral("gaming-pc.ts.net");
    store.upgradeLegacyIpRow(idB, colliding);

    // Neither row nor key may be overwritten or deleted.
    REQUIRE(store.remembered().size() == 2);
    CHECK(store.satelliteSharedKey(idA) == kKeyAA);
    CHECK(store.satelliteSharedKey(idB) == kKeyBB);
    for (const auto& r : store.remembered()) {
        if (r.id == idA) { CHECK(r.ip == QStringLiteral("100.64.0.1")); }
        if (r.id == idB) { CHECK(r.ip == QStringLiteral("100.64.0.2")); }
    }
}

TEST_CASE(
    "updateSatelliteAddress migrates pins, ports, and legacy keys without corrupting siblings",
    "[cstore][edit-address][d88]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "192.168.1.20", QStringLiteral("Den PC"), 9876));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.pins().pin("192.168.1.20", "fp-den");

    // Stable machineId row: IP, hostname, custom ports, and name update in place; TLS pin migrates.
    const auto moved = store.updateSatelliteAddress(midId("m1"), QStringLiteral("100.80.1.50"),
                                                    QStringLiteral("den.ts.net"), 9444, 9900,
                                                    QStringLiteral("Den Tailscale"));
    REQUIRE(moved.ok);
    CHECK(moved.newId == midId("m1"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK(store.pins().pinnedFingerprint("100.80.1.50") == QStringLiteral("fp-den"));
    CHECK_FALSE(store.pins().pinnedFingerprint("192.168.1.20").has_value());
    {
        const auto rows = store.remembered();
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].ip == QStringLiteral("100.80.1.50"));
        CHECK(rows[0].hostname == QStringLiteral("den.ts.net"));
        CHECK(rows[0].httpPort == 9444);
        CHECK(rows[0].udpPort == 9900);
        CHECK(rows[0].name == QStringLiteral("Den Tailscale"));
    }

    // Add a second host with a distinct pin; refusing to overwrite its conflicting pin protects
    // TLS.
    store.rememberSatellite(server("m2", "100.80.1.60", QStringLiteral("Lab PC"), 9876));
    store.setSatelliteSharedKey(midId("m2"), kKeyBB);
    store.pins().pin("100.80.1.60", "fp-lab");
    const auto pinCollision = store.updateSatelliteAddress(
        midId("m1"), QStringLiteral("100.80.1.60"), QString(), 9443, 9876, QString());
    CHECK_FALSE(pinCollision.ok);
    CHECK(pinCollision.errorToken == QStringLiteral("pinConflict"));
    CHECK(store.pins().pinnedFingerprint("100.80.1.50") == QStringLiteral("fp-den"));
    CHECK(store.pins().pinnedFingerprint("100.80.1.60") == QStringLiteral("fp-lab"));

    // Legacy IP-only row (no machineId): editing address migrates derived id, shared key, and pin.
    const auto legacy = server("", "192.168.1.77", QStringLiteral("Legacy PC"), 9876);
    const QString legacyOldId = legacy.id();
    store.rememberSatellite(legacy);
    store.setSatelliteSharedKey(legacyOldId, kKeyBB);
    store.pins().pin("192.168.1.77", "fp-legacy");

    const auto legacyMoved = store.updateSatelliteAddress(
        legacyOldId, QStringLiteral("192.168.1.88"), QString(), 9443, 9878, QString());
    REQUIRE(legacyMoved.ok);
    CHECK(legacyMoved.newId == QStringLiteral("wifi:192.168.1.88:9878"));
    CHECK(store.satelliteSharedKey(legacyMoved.newId) == kKeyBB);
    CHECK_FALSE(store.satelliteSharedKey(legacyOldId).has_value());
    CHECK(store.pins().pinnedFingerprint("192.168.1.88") == QStringLiteral("fp-legacy"));
    CHECK_FALSE(store.pins().pinnedFingerprint("192.168.1.77").has_value());

    // Unguarded stale pin at target IP (no other remembered host uses it): moving host replaces
    // the stale pin with its own trusted pin instead of dropping its own pin.
    store.pins().pin("100.80.1.99", "fp-stale-orphan");
    const auto replacedStale = store.updateSatelliteAddress(
        midId("m1"), QStringLiteral("100.80.1.99"), QString(), 9443, 9876, QString());
    REQUIRE(replacedStale.ok);
    CHECK(store.pins().pinnedFingerprint("100.80.1.99") == QStringLiteral("fp-den"));
    CHECK_FALSE(store.pins().pinnedFingerprint("100.80.1.50").has_value());

    // preserveOldPin=true migrates to the new IP while keeping the old IP pin intact.
    const auto preservedOld = store.updateSatelliteAddress(
        midId("m1"), QStringLiteral("100.80.1.101"), QString(), 9443, 9876, QString(),
        /*preserveOldPin=*/true);
    REQUIRE(preservedOld.ok);
    CHECK(store.pins().pinnedFingerprint("100.80.1.101") == QStringLiteral("fp-den"));
    CHECK(store.pins().pinnedFingerprint("100.80.1.99") == QStringLiteral("fp-den"));
}
