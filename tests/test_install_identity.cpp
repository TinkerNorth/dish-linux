// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Integration tests for X-1 / LIN-7 Device-Bound Install Identity:
//   - LinuxMachineAnchor primary (/etc/machine-id) + fallback (/var/lib/dbus/machine-id)
//     + oversized file rejection (N1)
//   - Case 1: FirstRun mints deviceId + machine-bound anchor
//   - Case 2: Keep preserves deviceId, Satellite keys, and Moonlight identity
//   - Pre-anchor upgrade (Adopt): preserves deviceId, Satellite keys (including
//     legacy wifi_shared_key/* migration), screen_grants, and Moonlight identity/certs
//     while writing install_machine_anchor; copying that anchored profile to another
//     PC triggers Renew cleanly
//   - Case 3: Copied / cloned install (mismatched valid 64-hex anchor) rotates
//             deviceId, clears Satellite keys & Moonlight client identity/host certs,
//             reconciles remembered Satellites into Found (never auto-dialing), and
//             enters Standing::Mixed on SecretService erase failure, corrupt host list,
//             or QSettings sync failure — blocking copied secrets AND blocking new
//             Satellite/Moonlight pairings with zero network traffic until next boot
//   - Case 4: Transient unreadable anchor, corrupt non-64-hex anchor, or SecretService
//             error preserves all pairings and performs ZERO QSettings mutations (X-15)

#include "FakePairingListener.h"
#include "QSettingsFixture.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"
#include "core/reducer/InstallIdentity.h"
#include "repository/ConnectionStore.h"
#include "repository/InstallIdentity.h"
#include "repository/MachineAnchorPort.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/MoonlightIdentityRepository.h"
#include "repository/SecretStorePort.h"
#include "repository/SettingsKeys.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/system/LinuxMachineAnchor.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QMap>
#include <QSettings>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUdpSocket>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using dish::models::DiscoveredServer;
using dish::reducer::InstallIdentityVerdict;
using dish::reducer::SatelliteTrust;
using dish::repository::ConnectionStore;
using dish::repository::InstallIdentity;
using dish::repository::InstallStanding;
using dish::repository::MoonlightBinding;
using dish::repository::MoonlightHost;
using dish::repository::MoonlightHostRepository;
using dish::repository::MoonlightIdentityRepository;
using dish::repository::SecretStorePort;
using dish::repository::StaticMachineAnchor;
using dish::source::moon::MoonlightManager;
using dish::source::system::LinuxMachineAnchor;
using dish::test::FakePairingListener;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

namespace {

constexpr const char* kMachineA = "11112222333344445555666677778888";
constexpr const char* kMachineB = "aaaaaabbbbbbccccccddddddeeeeeeff";
const QString kKeyHex = QString(64, QLatin1Char('a'));

QByteArray readAllBytes(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    return f.readAll();
}

struct PermissionsRestorer {
    QString dirPath;
    QString filePath;
    QFileDevice::Permissions dirPerms{};
    QFileDevice::Permissions filePerms{};
    ~PermissionsRestorer() {
        if (!dirPath.isEmpty()) { QFile::setPermissions(dirPath, dirPerms); }
        if (!filePath.isEmpty()) { QFile::setPermissions(filePath, filePerms); }
    }
};

class FakeSecretStore final : public SecretStorePort {
  public:
    bool isAvailable = true;
    bool failTryIds = false;
    bool failErase = false;
    QMap<QString, QString> items;

    bool available() const override { return isAvailable; }

    std::optional<QString> read(const QString& id) const override {
        if (!isAvailable) { return std::nullopt; }
        const auto it = items.constFind(id);
        return it == items.constEnd() ? std::nullopt : std::optional<QString>(it.value());
    }

    bool write(const QString& id, const QString& secretHex) override {
        if (!isAvailable) { return false; }
        items.insert(id, secretHex);
        return true;
    }

    bool erase(const QString& id) override {
        if (!isAvailable || failErase) { return false; }
        items.remove(id);
        return true;
    }

    std::vector<QString> ids() const override { return tryIds().value_or(std::vector<QString>{}); }

    std::optional<std::vector<QString>> tryIds() const override {
        if (!isAvailable || failTryIds) { return std::nullopt; }
        std::vector<QString> out;
        out.reserve(static_cast<std::size_t>(items.size()));
        for (auto it = items.cbegin(); it != items.cend(); ++it) { out.push_back(it.key()); }
        return out;
    }
};

DiscoveredServer makeSatellite(const QString& machineId, const QString& ip, int httpPort = 9443,
                               int udpPort = 9876) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.name = QStringLiteral("Desk PC");
    s.ip = ip;
    s.httpPort = httpPort;
    s.pairPort = httpPort;
    s.udpPort = udpPort;
    return s;
}

MoonlightHost makePairedMoonlightHost() {
    MoonlightHost h;
    h.uuid = QStringLiteral("moon-host-1");
    h.name = QStringLiteral("Living Room PC");
    h.address = QStringLiteral("192.168.1.50");
    h.serverCertPem =
        QStringLiteral("-----BEGIN CERTIFICATE-----\npinned\n-----END CERTIFICATE-----");
    h.macAddress = QStringLiteral("AA:BB:CC:DD:EE:FF");
    return h;
}

void writeFile(const QString& path, const QByteArray& content) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(f.write(content) == content.size());
    f.close();
}

} // namespace

TEST_CASE("LIN-7: LinuxMachineAnchor reads primary path, falls back on missing/invalid, and "
          "handles unreadable files",
          "[install-identity][linux]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString primary = dir.filePath(QStringLiteral("machine-id"));
    const QString fallback = dir.filePath(QStringLiteral("dbus-machine-id"));

    SECTION("reads primary path when valid") {
        writeFile(primary, "11112222333344445555666677778888\n");
        writeFile(fallback, "aaaaaabbbbbbccccccddddddeeeeeeff\n");
        const LinuxMachineAnchor anchor(primary, fallback);
        CHECK(anchor.readMachineId() == std::optional<std::string>(kMachineA));
    }

    SECTION("falls back when primary is missing") {
        writeFile(fallback, "aaaaaabbbbbbccccccddddddeeeeeeff\n");
        const LinuxMachineAnchor anchor(primary, fallback);
        CHECK(anchor.readMachineId() == std::optional<std::string>(kMachineB));
    }

    SECTION("falls back when primary holds uninitialized or all-zero sentinel") {
        writeFile(primary, "uninitialized\n");
        writeFile(fallback, "aaaaaabbbbbbccccccddddddeeeeeeff\n");
        const LinuxMachineAnchor anchor(primary, fallback);
        CHECK(anchor.readMachineId() == std::optional<std::string>(kMachineB));

        writeFile(primary, "00000000000000000000000000000000\n");
        CHECK(anchor.readMachineId() == std::optional<std::string>(kMachineB));
    }

    SECTION("falls back and rejects oversized machine-id files (>256 bytes)") {
        const QByteArray oversized =
            QByteArray("11112222333344445555666677778888") + QByteArray(300, ' ');
        writeFile(primary, oversized);
        writeFile(fallback, "aaaaaabbbbbbccccccddddddeeeeeeff\n");
        const LinuxMachineAnchor anchor(primary, fallback);
        CHECK(anchor.readMachineId() == std::optional<std::string>(kMachineB));

        writeFile(fallback, oversized);
        CHECK_FALSE(anchor.readMachineId().has_value());
    }

    SECTION("returns nullopt when both files are missing or unreadable") {
        const LinuxMachineAnchor anchor(primary, fallback);
        CHECK_FALSE(anchor.readMachineId().has_value());
    }
}

TEST_CASE("LIN-7 Case 1 & 2: first run mints deviceId+anchor; same device preserves identity and "
          "all pairings",
          "[install-identity][lin7]") {
    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);

    QString originalDeviceId;
    QString originalAnchor;
    QString originalMoonUniqueId;

    // Case 1: First run.
    {
        ConnectionStore store(settings, secrets, anchorA);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::FirstRun);
        CHECK(store.installIdentity().standing() == InstallStanding::Own);
        originalDeviceId = store.getOrCreateDeviceId();
        CHECK(originalDeviceId.size() == 32);

        originalAnchor = settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
        CHECK(originalAnchor.size() == 64);
        CHECK_FALSE(originalAnchor.contains(QString::fromLatin1(kMachineA)));

        // Pair a Satellite + a Moonlight host on Machine A.
        const DiscoveredServer sat =
            makeSatellite(QStringLiteral("sat-1"), QStringLiteral("10.0.0.5"));
        store.rememberSatellite(sat);
        store.setSatelliteSharedKey(sat.id(), kKeyHex);
        REQUIRE(secrets->read(sat.id()) == kKeyHex);

        MoonlightIdentityRepository moonIdRepo(settings);
        const auto moonId = moonIdRepo.ensureIdentity();
        REQUIRE(moonId.has_value());
        originalMoonUniqueId = moonId->uniqueId;

        MoonlightHostRepository moonHosts(settings);
        moonHosts.put(QStringLiteral("moon-host-1"), makePairedMoonlightHost());
    }

    // Case 2: Restart on the same machine -> everything stays untouched.
    {
        ConnectionStore reopened(settings, secrets, anchorA);
        CHECK(reopened.installIdentity().verdict() == InstallIdentityVerdict::Keep);
        CHECK(reopened.installIdentity().standing() == InstallStanding::Own);
        CHECK(reopened.getOrCreateDeviceId() == originalDeviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == originalAnchor);

        CHECK(reopened.satelliteSharedKey(QStringLiteral("mid:sat-1")) == kKeyHex);
        CHECK(reopened.remembered().size() == 1);

        MoonlightIdentityRepository moonIdRepo(settings);
        const auto moonId = moonIdRepo.identity();
        REQUIRE(moonId.has_value());
        CHECK(moonId->uniqueId == originalMoonUniqueId);

        MoonlightHostRepository moonHosts(settings);
        const auto host = moonHosts.get(QStringLiteral("moon-host-1"));
        REQUIRE(host.has_value());
        CHECK(host->paired());
    }
}

TEST_CASE("LIN-7 Case 3a: copied/cloned install rotates deviceId, clears secrets, reconciles "
          "Satellites into Found without auto-dialing, and updates anchor",
          "[install-identity][lin7]") {
    FakePairingListener listener(QHostAddress::LocalHost);
    QUdpSocket udp;
    REQUIRE(udp.bind(QHostAddress::LocalHost, 0));

    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    const DiscoveredServer sat = makeSatellite(
        QStringLiteral("sat-clone"), QStringLiteral("127.0.0.1"), listener.port(), udp.localPort());

    QString originalDeviceId;
    {
        ConnectionStore storeA(settings, secrets, anchorA);
        originalDeviceId = storeA.getOrCreateDeviceId();
        storeA.rememberSatellite(sat);
        storeA.setSatelliteSharedKey(sat.id(), kKeyHex);
        // Also seed a fallback plaintext key, a refusal marker on a second host,
        // and a remembered screen grant.
        settings->setValue(QLatin1String(keys::kSharedKeyPrefix) + QStringLiteral("mid:sat-2"),
                           QString());
        storeA.screenGrants().put(sat.id(),
                                  dish::models::RememberedScreenGrant{sat.id(), true, {}});

        MoonlightIdentityRepository moonIdRepo(settings);
        REQUIRE(moonIdRepo.ensureIdentity().has_value());
        MoonlightHostRepository moonHosts(settings);
        moonHosts.put(QStringLiteral("moon-host-1"), makePairedMoonlightHost());
        settings->sync();
    }

    // Boot the copied config + keyring on Machine B.
    {
        ConnectionStore storeB(settings, secrets, anchorB);
        CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(storeB.installIdentity().standing() == InstallStanding::Own);

        const QString newDeviceId = storeB.getOrCreateDeviceId();
        CHECK(newDeviceId.size() == 32);
        CHECK(newDeviceId != originalDeviceId);

        // Satellite secrets & screen grants are cleared; remembered list survives.
        CHECK_FALSE(storeB.satelliteSharedKey(sat.id()).has_value());
        CHECK_FALSE(storeB.isSatelliteSharedKeyRefused(QStringLiteral("mid:sat-2")));
        CHECK(secrets->items.isEmpty());
        CHECK(storeB.screenGrants().all().empty());
        REQUIRE(storeB.remembered().size() == 1);
        CHECK(storeB.remembered().first().id == sat.id());

        // Moonlight client identity is cleared AND host serverCertPem is cleared
        // while keeping remembered host name/IP/MAC.
        MoonlightIdentityRepository moonIdRepo(settings);
        CHECK_FALSE(moonIdRepo.identity().has_value());
        MoonlightHostRepository moonHosts(settings);
        const auto host = moonHosts.get(QStringLiteral("moon-host-1"));
        REQUIRE(host.has_value());
        CHECK_FALSE(host->paired());
        CHECK(host->name == QStringLiteral("Living Room PC"));
        CHECK(host->macAddress == QStringLiteral("AA:BB:CC:DD:EE:FF"));
    }

    // Next start on Machine B is Case 2 (Keep), and WifiConnectionManager keeps
    // the remembered Satellite in NotPaired (Found) and NEVER auto-dials it.
    {
        auto netStore = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat), anchorB);
        CHECK(netStore->facade().installIdentity().verdict() == InstallIdentityVerdict::Keep);

        dish::net::WifiConnectionManager wifi(
            netStore.get(), nullptr, nullptr,
            [](const std::atomic<bool>*) -> QList<DiscoveredServer> { return {}; });
        CHECK(wifi.trust(sat.id()) == SatelliteTrust::NotPaired);
        CHECK_FALSE(netStore->isKeyRefused(sat.id()));

        wifi.autoReconnectAll();
        QCoreApplication::processEvents();
        CHECK(listener.requests().empty());
        CHECK(listener.bytesReceived() == 0);
    }
}

TEST_CASE("LIN-7 Pre-anchor upgrade (Adopt): preserves deviceId, Satellite keys, legacy "
          "migration, screen_grants, and Moonlight pairings while writing anchor, then detects "
          "subsequent clone onto Machine B",
          "[install-identity][lin7]") {
    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    const QString oldId = QStringLiteral("0123456789abcdef0123456789abcdef");
    const QString satId = QStringLiteral("mid:upgrade-sat");
    const QString legacySatId = QStringLiteral("mid:legacy-sat");
    const QString legacyKey = QString(64, QLatin1Char('c'));

    // Simulate a v2.9.0 install: NO install_machine_anchor key!
    settings->setValue(QLatin1String(keys::kDeviceIdKey), oldId);
    settings->setValue(QLatin1String(keys::kLegacySharedKeyPrefix) + legacySatId, legacyKey);
    secrets->items.insert(satId, kKeyHex);
    settings->setValue(QLatin1String(keys::kScreenGrantsKey),
                       QByteArrayLiteral(R"([{"id":"mid:upgrade-sat","granted":true}])"));

    MoonlightIdentityRepository preMoonId(settings);
    const auto origMoon = preMoonId.ensureIdentity();
    REQUIRE(origMoon.has_value());
    MoonlightHostRepository preMoonHosts(settings);
    preMoonHosts.put(QStringLiteral("moon-host-1"), makePairedMoonlightHost());
    settings->sync();

    REQUIRE(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString().isEmpty());

    // Upgrade on Machine A -> Adopt preserves EVERYTHING and records install_machine_anchor.
    {
        ConnectionStore upgraded(settings, secrets, anchorA);
        CHECK(upgraded.installIdentity().verdict() == InstallIdentityVerdict::Adopt);
        CHECK(upgraded.installIdentity().standing() == InstallStanding::Own);
        CHECK_FALSE(upgraded.installIdentity().renewed());
        CHECK(upgraded.getOrCreateDeviceId() == oldId);
        CHECK(upgraded.satelliteSharedKey(satId) == kKeyHex);
        CHECK(upgraded.satelliteSharedKey(legacySatId) == legacyKey);
        CHECK_FALSE(settings->contains(QLatin1String(keys::kLegacySharedKeyPrefix) + legacySatId));
        CHECK(upgraded.screenGrants().get(satId).has_value());

        const auto moon = MoonlightIdentityRepository(settings).identity();
        REQUIRE(moon.has_value());
        CHECK(moon->uniqueId == origMoon->uniqueId);
        const auto host = MoonlightHostRepository(settings).get(QStringLiteral("moon-host-1"));
        REQUIRE(host.has_value());
        CHECK(host->paired());

        const QString anchor = settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
        CHECK(anchor.size() == 64);
    }

    // Subsequent boot on Machine A is Keep.
    {
        ConnectionStore kept(settings, secrets, anchorA);
        CHECK(kept.installIdentity().verdict() == InstallIdentityVerdict::Keep);
        CHECK(kept.getOrCreateDeviceId() == oldId);
    }

    // Copying the now-anchored profile onto Machine B cleanly triggers Renew.
    {
        ConnectionStore cloned(settings, secrets, anchorB);
        CHECK(cloned.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(cloned.installIdentity().standing() == InstallStanding::Own);
        CHECK(cloned.installIdentity().renewed());
        CHECK(cloned.getOrCreateDeviceId() != oldId);
        CHECK_FALSE(cloned.satelliteSharedKey(satId).has_value());
        CHECK_FALSE(cloned.satelliteSharedKey(legacySatId).has_value());
        CHECK(cloned.screenGrants().all().empty());
        CHECK_FALSE(MoonlightIdentityRepository(settings).identity().has_value());
        const auto host = MoonlightHostRepository(settings).get(QStringLiteral("moon-host-1"));
        REQUIRE(host.has_value());
        CHECK_FALSE(host->paired());
    }
}

TEST_CASE("LIN-7 Case 3d: corrupt moonlight_host_list JSON is preserved during Renew while "
          "entering Standing::Mixed so incomplete trust clear is never treated as Own (X-15)",
          "[install-identity][lin7][x15]") {
    auto settings = makeSharedSettings();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    QString origDeviceId;
    QString origAnchor;
    {
        ConnectionStore storeA(settings, nullptr, anchorA);
        origDeviceId = storeA.getOrCreateDeviceId();
        origAnchor = settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
        MoonlightIdentityRepository moonIdRepo(settings);
        REQUIRE(moonIdRepo.ensureIdentity().has_value());
    }

    const QByteArray corrupt = QByteArrayLiteral("{corrupt-moonlight-hosts");
    settings->setValue(QLatin1String(keys::kMoonlightHostListKey), corrupt);
    settings->sync();

    ConnectionStore storeB(settings, nullptr, anchorB);
    CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
    CHECK(storeB.installIdentity().standing() == InstallStanding::Mixed);
    CHECK_FALSE(storeB.installIdentity().renewed());
    CHECK(storeB.getOrCreateDeviceId() != origDeviceId);
    // Disk deviceId & anchor stay un-rotated until repair lets Renew complete cleanly.
    CHECK(settings->value(QLatin1String(keys::kDeviceIdKey)).toString() == origDeviceId);
    CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == origAnchor);
    CHECK_FALSE(MoonlightIdentityRepository(settings).identity().has_value());
    CHECK(settings->value(QLatin1String(keys::kMoonlightHostListKey)).toByteArray() == corrupt);
}

TEST_CASE("LIN-7 Case 3c: Standing::Mixed blocks copied secrets, refuses writes, guards all "
          "stores, blocks Satellite & Moonlight pairing with zero traffic, and retries next start",
          "[install-identity][lin7]") {
    FakePairingListener listener(QHostAddress::LocalHost);
    QTcpServer moonTcp;
    REQUIRE(moonTcp.listen(QHostAddress::LocalHost, 0));
    int moonConnections = 0;
    QObject::connect(&moonTcp, &QTcpServer::newConnection, [&] {
        ++moonConnections;
        while (auto* s = moonTcp.nextPendingConnection()) { s->close(); }
    });

    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    const QString satId = QStringLiteral("mid:sat-mixed");
    const DiscoveredServer sat = makeSatellite(QStringLiteral("sat-mixed"),
                                               QStringLiteral("127.0.0.1"), listener.port(), 9876);
    QString origDeviceId;
    {
        ConnectionStore storeA(settings, secrets, anchorA);
        origDeviceId = storeA.getOrCreateDeviceId();
        storeA.rememberSatellite(sat);
        storeA.setSatelliteSharedKey(satId, kKeyHex);
        storeA.screenGrants().put(satId, dish::models::RememberedScreenGrant{satId, true, {}});
        REQUIRE(secrets->read(satId) == kKeyHex);
        MoonlightIdentityRepository moonIdRepo(settings);
        REQUIRE(moonIdRepo.ensureIdentity().has_value());
        MoonlightHostRepository moonHosts(settings);
        moonHosts.put(QStringLiteral("moon-host-1"), makePairedMoonlightHost());
        settings->sync();
    }

    // Boot on Machine B with keyring refusing erase -> Standing::Mixed.
    secrets->failErase = true;
    const QString anchorBeforeB =
        settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
    {
        ConnectionStore storeB(settings, secrets, anchorB);
        CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(storeB.installIdentity().standing() == InstallStanding::Mixed);
        CHECK_FALSE(storeB.installIdentity().renewed());

        // Ephemeral fresh deviceId in memory; disk deviceId & anchor stay untouched.
        CHECK(storeB.getOrCreateDeviceId() != origDeviceId);
        CHECK(settings->value(QLatin1String(keys::kDeviceIdKey)).toString() == origDeviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == anchorBeforeB);

        // Copied key is invisible; writes and refusals are blocked (no wipe-on-next-boot loop!).
        CHECK_FALSE(storeB.satelliteSharedKey(satId).has_value());
        CHECK(storeB.sharedKeys().all().empty());
        const QString newKey = QString(64, QLatin1Char('b'));
        storeB.setSatelliteSharedKey(QStringLiteral("mid:sat-new"), newKey);
        CHECK_FALSE(storeB.satelliteSharedKey(QStringLiteral("mid:sat-new")).has_value());
        CHECK_FALSE(secrets->items.contains(QStringLiteral("mid:sat-new")));

        storeB.refuseSatelliteSharedKey(satId);
        CHECK_FALSE(storeB.isSatelliteSharedKeyRefused(satId));

        // Screen grants are blocked under Mixed.
        CHECK_FALSE(storeB.screenGrants().get(satId).has_value());
        CHECK(storeB.screenGrants().all().empty());
        storeB.screenGrants().put(satId, dish::models::RememberedScreenGrant{satId, true, {}});
        CHECK_FALSE(storeB.screenGrants().get(satId).has_value());

        // Re-seed a paired Moonlight host & identity in raw settings to verify repository-level
        // Mixed guards independently of clear().
        MoonlightHostRepository rawMoonHosts(settings);
        MoonlightHost loopbackMoon = makePairedMoonlightHost();
        loopbackMoon.address = QStringLiteral("127.0.0.1");
        loopbackMoon.httpPort = moonTcp.serverPort();
        loopbackMoon.httpsPort = moonTcp.serverPort();
        rawMoonHosts.put(QStringLiteral("moon-host-1"), loopbackMoon);
        MoonlightIdentityRepository rawMoonId(settings);
        REQUIRE(rawMoonId.ensureIdentity().has_value());

        MoonlightHostRepository mixedMoonHosts(settings, /*mixedStanding=*/true);
        const auto host = mixedMoonHosts.get(QStringLiteral("moon-host-1"));
        REQUIRE(host.has_value());
        CHECK_FALSE(host->paired());
        CHECK_FALSE(mixedMoonHosts.hasPairedHosts());
        MoonlightHost blockedHost = makePairedMoonlightHost();
        blockedHost.uuid = QStringLiteral("moon-host-blocked");
        mixedMoonHosts.put(blockedHost.uuid, blockedHost);
        mixedMoonHosts.upsert(blockedHost);
        CHECK_FALSE(rawMoonHosts.get(blockedHost.uuid).has_value());
        mixedMoonHosts.rememberBinding(
            MoonlightBinding{QStringLiteral("slot-0"), QStringLiteral("moon-host-1"), 0, {}});
        CHECK(rawMoonHosts.bindings().empty());

        MoonlightIdentityRepository mixedMoonId(settings, /*mixedStanding=*/true);
        CHECK_FALSE(mixedMoonId.identity().has_value());
        CHECK_FALSE(mixedMoonId.ensureIdentity().has_value());

        // MoonlightManager under Mixed blocks pair() with zero HTTP traffic.
        MoonlightManager moonMgr(
            settings, nullptr, nullptr,
            [](const std::atomic<bool>*) -> QList<dish::source::moon::DiscoveredMoonlightHost> {
                return {};
            },
            /*mixedStanding=*/true);
        bool moonFinishedFired = false;
        bool moonPairOk = true;
        QString moonReason;
        QObject::connect(&moonMgr, &MoonlightManager::pairingFinished,
                         [&](const QString&, bool ok, const QString& reason) {
                             moonFinishedFired = true;
                             moonPairOk = ok;
                             moonReason = reason;
                         });
        moonMgr.pair(QStringLiteral("moon-host-1"));
        QCoreApplication::processEvents();
        CHECK(moonFinishedFired);
        CHECK_FALSE(moonPairOk);
        CHECK(moonReason == QStringLiteral("crypto"));
        CHECK(moonConnections == 0);
    }

    // WifiConnectionManager under Mixed blocks pairWithPin, requestReversePairing, connectTo, and
    // connectCustomAddress with zero /api/pair traffic.
    {
        // Trigger Mixed in a net::ConnectionStore via a corrupt moonlight_host_list during Renew.
        auto netSettings = makeSharedSettings();
        {
            ConnectionStore seed(netSettings, nullptr, anchorA);
            seed.rememberSatellite(sat);
        }
        netSettings->setValue(QLatin1String(keys::kMoonlightHostListKey),
                              QByteArrayLiteral("{corrupt"));
        netSettings->sync();

        auto netStore = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(netSettings->fileName(), QSettings::IniFormat), anchorB);
        REQUIRE(netStore->facade().installIdentity().isMixedStanding());

        dish::net::WifiConnectionManager wifi(
            netStore.get(), nullptr, nullptr,
            [](const std::atomic<bool>*) -> QList<DiscoveredServer> { return {}; });
        int errorEvents = 0;
        QObject::connect(&wifi, &dish::net::WifiConnectionManager::connectionEvent,
                         [&](const dish::net::ConnectionEvent& evt) {
                             if (evt.kind == dish::net::ConnectionEventKind::Error) {
                                 ++errorEvents;
                             }
                         });

        wifi.pairWithPin(sat, QStringLiteral("1234"));
        wifi.requestReversePairing(sat);
        wifi.connectTo(sat);
        bool customCbFired = false;
        bool customOk = true;
        wifi.connectCustomAddress(
            QStringLiteral("127.0.0.1"), listener.port(), 9876,
            [&](const dish::net::WifiConnectionManager::CustomConnectResult& res) {
                customCbFired = true;
                customOk = res.ok;
            });
        QCoreApplication::processEvents();

        CHECK(errorEvents >= 3);
        CHECK(customCbFired);
        CHECK_FALSE(customOk);
        CHECK(listener.requests().empty());
        CHECK(listener.bytesReceived() == 0);
    }

    // Next start when keyring unlocks completes Renew cleanly and updates anchor.
    secrets->failErase = false;
    {
        ConnectionStore storeB2(settings, secrets, anchorB);
        CHECK(storeB2.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(storeB2.installIdentity().standing() == InstallStanding::Own);
        CHECK(storeB2.installIdentity().renewed());
        CHECK(secrets->items.isEmpty());
        CHECK(settings->value(QLatin1String(keys::kDeviceIdKey)).toString() != origDeviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() != anchorBeforeB);
    }
}

TEST_CASE("LIN-7 Case 3e: QSettings write/sync failure during Renew enters Standing::Mixed "
          "instead of Own",
          "[install-identity][lin7][x15]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString iniPath = dir.filePath(QStringLiteral("dish.conf"));
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    {
        auto seed = std::make_shared<QSettings>(iniPath, QSettings::IniFormat);
        ConnectionStore storeA(seed, nullptr, anchorA);
        storeA.setSatelliteSharedKey(QStringLiteral("mid:ro-sat"), kKeyHex);
        seed->sync();
        REQUIRE(seed->status() == QSettings::NoError);
    }

    const QFileInfo dirInfo(dir.path());
    const QFileInfo fileInfo(iniPath);
    PermissionsRestorer restorer{dir.path(), iniPath, dirInfo.permissions(),
                                 fileInfo.permissions()};

    // Make both the file and parent directory read-only so QSettings can read
    // the file cleanly on construction, then fails on sync() during Renew.
    REQUIRE(QFile::setPermissions(iniPath, QFileDevice::ReadOwner | QFileDevice::ReadGroup |
                                               QFileDevice::ReadOther));
    REQUIRE(QFile::setPermissions(dir.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner |
                                                  QFileDevice::ReadGroup | QFileDevice::ExeGroup));

    {
        auto roSettings = std::make_shared<QSettings>(iniPath, QSettings::IniFormat);
        if (roSettings->isWritable()) {
            // Running as root bypasses POSIX DAC permissions; skip only in that environment.
            SUCCEED("Skipping POSIX read-only sync test under privileged uid");
        } else {
            ConnectionStore storeB(roSettings, nullptr, anchorB);
            CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
            CHECK(storeB.installIdentity().standing() == InstallStanding::Mixed);
            CHECK_FALSE(storeB.installIdentity().renewed());
            CHECK_FALSE(storeB.satelliteSharedKey(QStringLiteral("mid:ro-sat")).has_value());
        }
    }
}

TEST_CASE("LIN-7 Case 4: transient unreadable machine-id, corrupt non-64-hex anchor, or "
          "SecretService error NEVER wipes pairings or mutates QSettings (X-15 safe)",
          "[install-identity][lin7][x15]") {
    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);

    const QString satId = QStringLiteral("mid:sat-keep");
    const QString legacySatId = QStringLiteral("mid:legacy-keep");
    QString origDeviceId;
    QString origAnchor;
    QString origMoonUniqueId;
    {
        ConnectionStore storeA(settings, secrets, anchorA);
        origDeviceId = storeA.getOrCreateDeviceId();
        origAnchor = settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
        storeA.setSatelliteSharedKey(satId, kKeyHex);
        MoonlightIdentityRepository moonIdRepo(settings);
        const auto moonId = moonIdRepo.ensureIdentity();
        REQUIRE(moonId.has_value());
        origMoonUniqueId = moonId->uniqueId;
        MoonlightHostRepository moonHosts(settings);
        moonHosts.put(QStringLiteral("moon-host-1"), makePairedMoonlightHost());
        // Seed legacy keys to prove migrateLegacyNamespaces NEVER mutates QSettings
        // when InstallIdentity settles as PreserveUnavailable (B2 / X-15).
        settings->setValue(QLatin1String(keys::kLegacyWifiListKey), QByteArrayLiteral("[]"));
        settings->setValue(QLatin1String(keys::kLegacySharedKeyPrefix) + legacySatId, kKeyHex);
        settings->sync();
    }

    const QByteArray bytesBefore = readAllBytes(settings->fileName());

    SECTION("unreadable / missing machine-id preserves everything with zero QSettings writes") {
        auto unavailable = std::make_shared<StaticMachineAnchor>(std::nullopt);
        auto reopened = std::make_shared<QSettings>(settings->fileName(), QSettings::IniFormat);
        ConnectionStore store(reopened, secrets, unavailable);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::PreserveUnavailable);
        CHECK(store.getOrCreateDeviceId() == origDeviceId);
        CHECK(reopened->value(QLatin1String(keys::kInstallAnchorKey)).toString() == origAnchor);
        CHECK(store.satelliteSharedKey(satId) == kKeyHex);
        CHECK(MoonlightIdentityRepository(reopened).identity()->uniqueId == origMoonUniqueId);
        CHECK(MoonlightHostRepository(reopened).get(QStringLiteral("moon-host-1"))->paired());
        CHECK(readAllBytes(settings->fileName()) == bytesBefore);
    }

    SECTION("transient SecretService tryIds() failure preserves everything even on mismatch") {
        secrets->failTryIds = true;
        auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);
        auto reopened = std::make_shared<QSettings>(settings->fileName(), QSettings::IniFormat);
        ConnectionStore store(reopened, secrets, anchorB);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::PreserveUnavailable);
        CHECK(store.getOrCreateDeviceId() == origDeviceId);
        CHECK(reopened->value(QLatin1String(keys::kInstallAnchorKey)).toString() == origAnchor);
        CHECK(secrets->items.value(satId) == kKeyHex);
        CHECK(MoonlightIdentityRepository(reopened).identity()->uniqueId == origMoonUniqueId);
        CHECK(MoonlightHostRepository(reopened).get(QStringLiteral("moon-host-1"))->paired());
        CHECK(readAllBytes(settings->fileName()) == bytesBefore);
    }

    SECTION("corrupt non-64-hex install_machine_anchor preserves everything with zero writes") {
        settings->setValue(QLatin1String(keys::kInstallAnchorKey),
                           QStringLiteral("corrupt-truncated-anchor"));
        settings->sync();
        const QByteArray corruptBytes = readAllBytes(settings->fileName());

        auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);
        auto reopened = std::make_shared<QSettings>(settings->fileName(), QSettings::IniFormat);
        ConnectionStore store(reopened, secrets, anchorB);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::PreserveUnavailable);
        CHECK(store.getOrCreateDeviceId() == origDeviceId);
        CHECK(store.satelliteSharedKey(satId) == kKeyHex);
        CHECK(MoonlightIdentityRepository(reopened).identity()->uniqueId == origMoonUniqueId);
        CHECK(MoonlightHostRepository(reopened).get(QStringLiteral("moon-host-1"))->paired());
        CHECK(readAllBytes(settings->fileName()) == corruptBytes);
    }
}
