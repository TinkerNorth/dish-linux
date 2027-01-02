// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppSettings.h"
#include "repository/ConnectionStore.h"

#include "repository/SettingsKeys.h"

#include <QSet>
#include <QStringList>
#include <utility>

namespace dish::repository {

namespace {

// Matches WifiConnection::idFor verbatim (both call server.id()): the session
// manager files a satellite's pairing key under that id.
QString idForServer(const models::DiscoveredServer& server) { return server.id(); }

bool isBlank(const QString& s) { return s.trimmed().isEmpty(); }

// One-time in-place upgrade: older installs kept the remembered list under
// "wifi_list" and pairing keys under "wifi_shared_key/<id>". Copying them into
// the current namespaces is what spares those users a forced re-pair.
// Idempotent: skips once the new keys exist.
void migrateLegacyNamespaces(QSettings& settings) {
    if (settings.status() != QSettings::NoError) { return; }
    bool changed = false;
    if (!settings.contains(QLatin1String(keys::kSatelliteListKey)) &&
        settings.contains(QLatin1String(keys::kLegacyWifiListKey))) {
        settings.setValue(QLatin1String(keys::kSatelliteListKey),
                          settings.value(QLatin1String(keys::kLegacyWifiListKey)));
        changed = true;
    }
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    QStringList legacyKeys;
    for (const auto& key : settings.allKeys()) {
        if (key.startsWith(legacyPrefix)) { legacyKeys.append(key); }
    }
    for (const auto& legacyKey : legacyKeys) {
        const QString id = legacyKey.mid(legacyPrefix.size());
        const QString newKey = QLatin1String(keys::kSharedKeyPrefix) + id;
        if (!settings.contains(newKey)) { settings.setValue(newKey, settings.value(legacyKey)); }
        // Drop the legacy copy once the current namespace holds it. This used to
        // be harmless duplication inside one plaintext file; now that keys move
        // to the keyring it is the difference between a secret leaving the disk
        // and a forgotten second copy of it staying there forever.
        settings.remove(legacyKey);
        changed = true;
    }
    if (changed) { settings.sync(); }
}

} // namespace

ConnectionStore::ConnectionStore(std::shared_ptr<QSettings> settings,
                                 std::shared_ptr<SecretStorePort> secrets,
                                 std::shared_ptr<IMachineAnchorPort> machineAnchor)
    : settings_(settings ? std::move(settings) : repository::makeSettings()),
      installIdentity_(
          std::make_unique<InstallIdentity>(settings_, secrets, std::move(machineAnchor))),
      satellites_(nullptr), keys_(nullptr), pins_(nullptr), screenGrants_(nullptr) {
    const InstallSettleResult settled = installIdentity_->settle();
    const bool allowLegacyMigration =
        settled.standing == InstallStanding::Own && !installIdentity_->isDeferringPersistence() &&
        (settled.verdict == reducer::InstallIdentityVerdict::Keep ||
         settled.verdict == reducer::InstallIdentityVerdict::Adopt ||
         settled.verdict == reducer::InstallIdentityVerdict::FirstRun);
    if (allowLegacyMigration) { migrateLegacyNamespaces(*settings_); }

    const bool mixed = settled.standing == InstallStanding::Mixed;
    auto effectiveSecrets =
        InstallIdentity::effectiveSecretStore(settled.standing, std::move(secrets));
    satellites_ = std::make_unique<RememberedSatelliteRepository>(settings_);
    keys_ = std::make_unique<SatelliteSharedKeyRepository>(settings_, std::move(effectiveSecrets),
                                                           mixed);
    pins_ = std::make_unique<SatellitePinRepository>(settings_);
    screenGrants_ = std::make_unique<RememberedScreenGrantRepository>(settings_, mixed);
}

QString ConnectionStore::getOrCreateDeviceId() { return installIdentity_->deviceId(); }

QList<models::RememberedWifi> ConnectionStore::remembered() const {
    const auto all = satellites_->all();
    return {all.begin(), all.end()};
}

bool ConnectionStore::refreshKnownBox(const models::DiscoveredServer& server) {
    // A stable row is one that DID advertise a machineId; refreshing it in place
    // is what stops an ip:port ghost being minted beside it.
    for (const auto& row : satellites_->all()) {
        if (!isBlank(row.machineId) && row.ip == server.ip && row.udpPort == server.udpPort) {
            models::RememberedWifi refreshed = row;
            refreshed.name = server.name;
            if (!isBlank(server.hostname)) { refreshed.hostname = server.hostname; }
            refreshed.pairPort = server.pairPort;
            refreshed.httpPort = server.httpPort;
            if (refreshed != row) { satellites_->put(refreshed.id, refreshed); }
            return true;
        }
    }
    return false;
}

QString ConnectionStore::collapseLegacyGhosts(const models::DiscoveredServer& server,
                                              const QString& id) {
    // Carry each ghost's pairing key and persisted hostname forward to the
    // stable id, never overwriting an existing key — the stable row's own key wins.
    QString inheritedHostname;
    for (const auto& row : satellites_->all()) {
        if (isBlank(row.machineId) && row.ip == server.ip && row.udpPort == server.udpPort) {
            if (inheritedHostname.isEmpty() && !isBlank(row.hostname)) {
                inheritedHostname = row.hostname;
            }
            keys_->move(row.id, id);
            if (!screenGrants_->get(id).has_value()) {
                if (const auto ghostGrant = screenGrants_->get(row.id)) {
                    screenGrants_->put(id, *ghostGrant);
                }
            }
            screenGrants_->remove(row.id);
            satellites_->remove(row.id);
        }
    }
    return inheritedHostname;
}

void ConnectionStore::collapseLegacyIpRows(const models::DiscoveredServer& server,
                                           const QString& id) {
    // When a manual hostname entry is saved at the same IP+udpPort as an older
    // IP-only row (no machineId, no hostname), carry the pairing key forward and
    // drop the duplicate legacy row. Rows with a different hostname are left alone.
    for (const auto& row : satellites_->all()) {
        if (row.id != id && isBlank(row.machineId) && isBlank(row.hostname) &&
            row.ip == server.ip && row.udpPort == server.udpPort) {
            keys_->move(row.id, id);
            if (!screenGrants_->get(id).has_value()) {
                if (const auto ghostGrant = screenGrants_->get(row.id)) {
                    screenGrants_->put(id, *ghostGrant);
                }
            }
            screenGrants_->remove(row.id);
            satellites_->remove(row.id);
        }
    }
}

bool ConnectionStore::otherRememberedUsesIp(const QString& ip, const QString& excludeId) const {
    if (ip.isEmpty()) { return false; }
    for (const auto& row : satellites_->all()) {
        if (row.id != excludeId && row.ip == ip) { return true; }
    }
    return false;
}

void ConnectionStore::migratePinOnAddressChange(const std::optional<QString>& oldIp,
                                                const QString& newIp, const QString& movingId,
                                                bool preserveOldPin) {
    // A pin already trusted at the new address is NOT overwritten. The old-address
    // pin is dropped ONLY when no sibling satellite still uses `*oldIp`.
    if (!oldIp.has_value() || *oldIp == newIp) { return; }
    if (!pins_->pinnedFingerprint(newIp).has_value()) {
        if (const auto oldPin = pins_->pinnedFingerprint(*oldIp)) { pins_->pin(newIp, *oldPin); }
    }
    if (!preserveOldPin && !otherRememberedUsesIp(*oldIp, movingId)) { pins_->forget(*oldIp); }
}

void ConnectionStore::upgradeLegacyIpRow(const QString& oldId,
                                         const models::DiscoveredServer& upgraded) {
    const QString newId = idForServer(upgraded);
    if (oldId.isEmpty() || oldId == newId) { return; }
    // Defense in depth: never overwrite an existing target row or delete a colliding
    // legacy sibling when the target identity already exists in the store.
    if (satellites_->get(newId).has_value() || keys_->get(newId).has_value()) { return; }
    const auto oldRow = satellites_->get(oldId);
    if (oldRow.has_value() && (!isBlank(oldRow->machineId) || !isBlank(oldRow->hostname))) {
        return;
    }
    keys_->move(oldId, newId);
    if (!screenGrants_->get(newId).has_value()) {
        if (const auto oldGrant = screenGrants_->get(oldId)) {
            screenGrants_->put(newId, *oldGrant);
        }
    }
    screenGrants_->remove(oldId);
    if (oldRow.has_value()) {
        models::RememberedWifi migrated = *oldRow;
        migrated.id = newId;
        migrated.name = upgraded.name.isEmpty() ? oldRow->name : upgraded.name;
        migrated.ip = upgraded.ip;
        migrated.hostname = upgraded.hostname;
        migrated.udpPort = upgraded.udpPort;
        migrated.pairPort = upgraded.pairPort;
        migrated.httpPort = upgraded.httpPort;
        satellites_->remove(oldId);
        satellites_->put(newId, migrated);
    }
}

ConnectionStore::UpdateAddressResult
ConnectionStore::updateSatelliteAddress(const QString& oldId, const QString& newIp,
                                        const QString& newHostname, int newHttpPort, int newUdpPort,
                                        const QString& newName, bool preserveOldPin) {
    const auto oldRow = satellites_->get(oldId);
    if (!oldRow.has_value()) { return {false, {}, QStringLiteral("notFound")}; }

    models::RememberedWifi updated = *oldRow;
    updated.ip = newIp.trimmed();
    updated.hostname = newHostname.trimmed().toLower();
    updated.httpPort = newHttpPort > 0 ? newHttpPort : models::kDefaultHttpPort;
    updated.pairPort = updated.httpPort;
    updated.udpPort = newUdpPort > 0 ? newUdpPort : models::kDefaultUdpPort;
    if (!newName.trimmed().isEmpty()) { updated.name = newName.trimmed(); }

    const QString newId = idForServer(updated.toDiscovered());
    updated.id = newId;

    if (newId != oldId && (satellites_->get(newId).has_value() || keys_->get(newId).has_value())) {
        return {false, {}, QStringLiteral("conflict")};
    }

    if (oldRow->ip != updated.ip) {
        const auto oldPin = pins_->pinnedFingerprint(oldRow->ip);
        const auto targetPin = pins_->pinnedFingerprint(updated.ip);
        const bool targetGuarded = otherRememberedUsesIp(updated.ip, oldId);
        if (targetGuarded && oldPin.has_value() && targetPin.has_value() &&
            targetPin->compare(*oldPin, Qt::CaseInsensitive) != 0) {
            return {false, {}, QStringLiteral("pinConflict")};
        }
        // When no other remembered satellite guards `updated.ip`, explicitly write
        // this host's trusted pin (replacing any unguarded stale pin at `updated.ip`),
        // then drop `oldRow->ip` only when no sibling still depends on it.
        if (oldPin.has_value() && (!targetGuarded || !targetPin.has_value())) {
            pins_->pin(updated.ip, *oldPin);
        }
        if (!preserveOldPin && !otherRememberedUsesIp(oldRow->ip, oldId)) {
            pins_->forget(oldRow->ip);
        }
    }

    if (newId != oldId) {
        keys_->move(oldId, newId);
        if (const auto oldGrant = screenGrants_->get(oldId)) {
            screenGrants_->put(newId, *oldGrant);
        }
        screenGrants_->remove(oldId);
        satellites_->remove(oldId);
    }
    satellites_->put(newId, updated);
    return {true, newId, {}};
}

void ConnectionStore::rememberSatellite(const models::DiscoveredServer& server,
                                        bool preserveOldPin) {
    // A beacon without a machineId never mints a fresh row.
    if (isBlank(server.machineId) && refreshKnownBox(server)) { return; }

    const QString id = idForServer(server);
    QString inheritedHostname;
    if (!isBlank(server.machineId)) {
        inheritedHostname = collapseLegacyGhosts(server, id);
    } else if (!isBlank(server.hostname)) {
        collapseLegacyIpRows(server, id);
    }

    const auto existing = satellites_->get(id);
    const std::optional<QString> oldIp =
        existing.has_value() ? std::optional<QString>(existing->ip) : std::nullopt;
    migratePinOnAddressChange(oldIp, server.ip, id, preserveOldPin);

    models::RememberedWifi row;
    row.id = id;
    row.name = server.name;
    row.ip = server.ip;
    if (!isBlank(server.hostname)) {
        row.hostname = server.hostname;
    } else if (existing.has_value() && !isBlank(existing->hostname)) {
        row.hostname = existing->hostname;
    } else {
        row.hostname = std::move(inheritedHostname);
    }
    row.udpPort = server.udpPort;
    row.pairPort = server.pairPort;
    row.httpPort = server.httpPort;
    row.machineId = server.machineId;
    if (!existing.has_value() || *existing != row) { satellites_->put(id, row); }
}

void ConnectionStore::refreshFromDiscovery(const QList<models::DiscoveredServer>& discovered) {
    const auto rows = satellites_->all();
    QSet<QString> knownIds;
    for (const auto& r : rows) { knownIds.insert(r.id); }

    for (const auto& server : discovered) {
        // A beacon without a machineId never re-points a remembered row.
        if (isBlank(server.machineId)) { continue; }
        const QString id = idForServer(server);
        bool eligible = knownIds.contains(id);
        if (!eligible) {
            // Or a legacy ip:port row this stable server is the upgrade of.
            for (const auto& r : rows) {
                if (isBlank(r.machineId) && r.ip == server.ip && r.udpPort == server.udpPort) {
                    eligible = true;
                    break;
                }
            }
        }
        if (!eligible) { continue; }
        // Refuse to re-point a known pinned satellite onto an IP already owned by a
        // different remembered satellite with a conflicting cert pin.
        models::DiscoveredServer merged = server;
        if (const auto existing = satellites_->get(id); existing.has_value()) {
            if (existing->ip != server.ip && otherRememberedUsesIp(server.ip, id)) {
                const auto oldPin = pins_->pinnedFingerprint(existing->ip);
                const auto targetPin = pins_->pinnedFingerprint(server.ip);
                if (oldPin.has_value() && targetPin.has_value() &&
                    targetPin->compare(*oldPin, Qt::CaseInsensitive) != 0) {
                    continue;
                }
            }
            if (merged.udpPort == models::kDefaultUdpPort &&
                existing->udpPort != models::kDefaultUdpPort) {
                merged.udpPort = existing->udpPort;
            }
        }
        rememberSatellite(merged);
    }
}

void ConnectionStore::forgetSatellite(const QString& id, bool preservePin) {
    // Pin is keyed by IP; drop it via the row's IP only if no sibling row shares it.
    if (const auto row = satellites_->get(id)) {
        if (!preservePin && !otherRememberedUsesIp(row->ip, id)) { pins_->forget(row->ip); }
    }
    // Key before row: a crash mid-forget then leaves a re-pairable row rather
    // than an orphaned key.
    keys_->remove(id);
    screenGrants_->remove(id);
    satellites_->remove(id);
}

std::optional<QString> ConnectionStore::satelliteSharedKey(const QString& id) const {
    if (installIdentity_->isMixedStanding()) { return std::nullopt; }
    return keys_->get(id);
}

void ConnectionStore::setSatelliteSharedKey(const QString& id, const QString& keyHex) {
    if (installIdentity_->isMixedStanding()) { return; }
    keys_->put(id, keyHex);
}

void ConnectionStore::refuseSatelliteSharedKey(const QString& id) {
    if (installIdentity_->isMixedStanding()) { return; }
    keys_->refuse(id);
}

bool ConnectionStore::isSatelliteSharedKeyRefused(const QString& id) const {
    if (installIdentity_->isMixedStanding()) { return false; }
    return keys_->isRefused(id);
}

} // namespace dish::repository
