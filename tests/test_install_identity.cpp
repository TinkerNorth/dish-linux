// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Integration tests for X-1 / LIN-7 Device-Bound Install Identity:
//   - LinuxMachineAnchor primary (/etc/machine-id) + fallback (/var/lib/dbus/machine-id)
//   - Case 1: First run mints deviceId + machine-bound anchor
//   - Case 2: Same device preserves deviceId, Satellite keys, and Moonlight identity
//   - Case 3: Copied / cloned install (mismatched or missing anchor) regenerates
//             deviceId, clears Satellite keys & Moonlight client identity/host certs,
//             reconciles remembered Satellites into Found (never auto-dialing), and
//             handles partial SecretService erase failure via Standing::Mixed
//   - Case 4: Transient unreadable anchor / SecretService error preserves all
//             pairings and identity untouched (X-15 safe)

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
#include "source/system/LinuxMachineAnchor.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QMap>
#include <QSettings>
#include <QString>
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
using dish::repository::MoonlightHost;
using dish::repository::MoonlightHostRepository;
using dish::repository::MoonlightIdentityRepository;
using dish::repository::SecretStorePort;
using dish::repository::StaticMachineAnchor;
using dish::source::system::LinuxMachineAnchor;
using dish::test::FakePairingListener;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

namespace {

constexpr const char* kMachineA = "11112222333344445555666677778888";
constexpr const char* kMachineB = "aaaaaabbbbbbccccccddddddeeeeeeff";
const QString kKeyHex = QString(64, QLatin1Char('a'));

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

TEST_CASE("LIN-7 Case 3d: corrupt moonlight_host_list JSON is preserved during Renew while "
          "client identity is cleared (X-15 safe)",
          "[install-identity][lin7][x15]") {
    auto settings = makeSharedSettings();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    {
        ConnectionStore storeA(settings, nullptr, anchorA);
        MoonlightIdentityRepository moonIdRepo(settings);
        REQUIRE(moonIdRepo.ensureIdentity().has_value());
    }

    const QByteArray corrupt = QByteArrayLiteral("{corrupt-moonlight-hosts");
    settings->setValue(QLatin1String(keys::kMoonlightHostListKey), corrupt);
    settings->sync();

    ConnectionStore storeB(settings, nullptr, anchorB);
    CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
    CHECK_FALSE(MoonlightIdentityRepository(settings).identity().has_value());
    CHECK(settings->value(QLatin1String(keys::kMoonlightHostListKey)).toByteArray() == corrupt);
}

TEST_CASE("LIN-7 Case 3b: missing anchor with roaming identity or keys triggers Renew",
          "[install-identity][lin7]") {
    auto settings = makeSharedSettings();
    const QString oldId = QStringLiteral("0123456789abcdef0123456789abcdef");
    settings->setValue(QLatin1String(keys::kDeviceIdKey), oldId);
    settings->setValue(QLatin1String(keys::kSharedKeyPrefix) + QStringLiteral("mid:roam"), kKeyHex);
    settings->sync();

    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    ConnectionStore store(settings, nullptr, anchorA);
    CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::Renew);
    CHECK(store.getOrCreateDeviceId() != oldId);
    CHECK_FALSE(store.satelliteSharedKey(QStringLiteral("mid:roam")).has_value());
    CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString().size() == 64);
}

TEST_CASE("LIN-7 Case 3c: SecretService erase failure during clone Renew enters Standing::Mixed "
          "and blocks copied keys until next start",
          "[install-identity][lin7]") {
    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);
    auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);

    const QString satId = QStringLiteral("mid:sat-mixed");
    {
        ConnectionStore storeA(settings, secrets, anchorA);
        storeA.setSatelliteSharedKey(satId, kKeyHex);
        REQUIRE(secrets->read(satId) == kKeyHex);
    }

    // Boot on Machine B with keyring refusing erase: Standing::Mixed blocks
    // reading the copied key AND keeps the old anchor so next start retries.
    secrets->failErase = true;
    const QString anchorBeforeB =
        settings->value(QLatin1String(keys::kInstallAnchorKey)).toString();
    {
        ConnectionStore storeB(settings, secrets, anchorB);
        CHECK(storeB.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(storeB.installIdentity().standing() == InstallStanding::Mixed);
        CHECK_FALSE(storeB.satelliteSharedKey(satId).has_value());
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == anchorBeforeB);

        // Fresh pairing written during this Mixed run works immediately.
        const QString newKey = QString(64, QLatin1Char('b'));
        storeB.setSatelliteSharedKey(QStringLiteral("mid:sat-new"), newKey);
        CHECK(storeB.satelliteSharedKey(QStringLiteral("mid:sat-new")) == newKey);
    }

    // Next start when keyring unlocks completes Renew cleanly and updates anchor.
    secrets->failErase = false;
    {
        ConnectionStore storeB2(settings, secrets, anchorB);
        CHECK(storeB2.installIdentity().verdict() == InstallIdentityVerdict::Renew);
        CHECK(storeB2.installIdentity().standing() == InstallStanding::Own);
        CHECK(secrets->items.isEmpty());
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() != anchorBeforeB);
    }
}

TEST_CASE("LIN-7 Case 4: transient unreadable machine-id or SecretService error NEVER wipes "
          "pairings or regenerates identity (X-15 safe)",
          "[install-identity][lin7][x15]") {
    auto settings = makeSharedSettings();
    auto secrets = std::make_shared<FakeSecretStore>();
    auto anchorA = std::make_shared<StaticMachineAnchor>(kMachineA);

    const QString satId = QStringLiteral("mid:sat-keep");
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
    }

    SECTION("unreadable / missing machine-id preserves everything") {
        auto unavailable = std::make_shared<StaticMachineAnchor>(std::nullopt);
        ConnectionStore store(settings, secrets, unavailable);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::PreserveUnavailable);
        CHECK(store.getOrCreateDeviceId() == origDeviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == origAnchor);
        CHECK(store.satelliteSharedKey(satId) == kKeyHex);
        CHECK(MoonlightIdentityRepository(settings).identity()->uniqueId == origMoonUniqueId);
        CHECK(MoonlightHostRepository(settings).get(QStringLiteral("moon-host-1"))->paired());
    }

    SECTION("transient SecretService tryIds() failure preserves everything even on mismatch") {
        secrets->failTryIds = true;
        auto anchorB = std::make_shared<StaticMachineAnchor>(kMachineB);
        ConnectionStore store(settings, secrets, anchorB);
        CHECK(store.installIdentity().verdict() == InstallIdentityVerdict::PreserveUnavailable);
        CHECK(store.getOrCreateDeviceId() == origDeviceId);
        CHECK(settings->value(QLatin1String(keys::kInstallAnchorKey)).toString() == origAnchor);
        CHECK(secrets->items.value(satId) == kKeyHex);
        CHECK(MoonlightIdentityRepository(settings).identity()->uniqueId == origMoonUniqueId);
        CHECK(MoonlightHostRepository(settings).get(QStringLiteral("moon-host-1"))->paired());
    }
}
