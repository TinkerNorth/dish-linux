// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ConnectionStore — Coordinator over the three trust+identity repos (remembered
// list, pairing keys, cert pins). It re-exposes them by reference (never
// mirrored) so the TLS seam and the session manager read the SAME stores, and it
// owns the identity rules:
//
//   * machineId is the stable identity — a box re-appearing at a new IP under
//     the same machineId folds its legacy "ip:port" ghost row and carries the
//     cert pin + pairing key across, so an address change never forces a re-pair.
//   * a beacon WITHOUT a machineId refreshes an existing stable row at the same
//     address in place rather than minting an "ip:port" ghost.
//   * forget() drops the row + its pairing key + its cert pin together.

#pragma once

#include "Models/Models.h"
#include "repository/InstallIdentity.h"
#include "repository/MachineAnchorPort.h"
#include "repository/RememberedSatelliteRepository.h"
#include "repository/RememberedScreenGrantRepository.h"
#include "repository/SatellitePinRepository.h"
#include "repository/SatelliteSharedKeyRepository.h"

#include <QList>
#include <QSettings>
#include <QString>

#include <memory>
#include <optional>

namespace dish::repository {

class ConnectionStore {
  public:
    // nullptr backs all three repos on the shared HKCU store; tests pass one
    // shared QSettings so namespace isolation and migration stay observable.
    // `secrets` is forwarded to the shared-key repository. Null (the default)
    // keeps keys in the config file, which is what every test wants; the
    // production wiring in net::ConnectionStore passes a real one.
    explicit ConnectionStore(std::shared_ptr<QSettings> settings = nullptr,
                             std::shared_ptr<SecretStorePort> secrets = nullptr,
                             std::shared_ptr<IMachineAnchorPort> machineAnchor = nullptr);

    // The stable per-install device id (the X-Device-Id machineId). Owned by InstallIdentity.
    QString getOrCreateDeviceId();
    const InstallIdentity& installIdentity() const noexcept { return *installIdentity_; }

    SatellitePinRepository& pins() { return *pins_; }
    SatelliteSharedKeyRepository& sharedKeys() { return *keys_; }
    RememberedSatelliteRepository& satellites() { return *satellites_; }
    RememberedScreenGrantRepository& screenGrants() { return *screenGrants_; }

    QList<models::RememberedWifi> remembered() const;

    // Upsert a satellite seen by discovery / confirmed by a session, applying the
    // identity rules above. Idempotent: an identical row is not re-written.
    // `preserveOldPin` keeps the previous IP's cert pin intact even when no other
    // remembered row shares it (e.g. a live unremembered connection still uses it).
    void rememberSatellite(const models::DiscoveredServer& server, bool preserveOldPin = false);

    // Upgrades a legacy IP-only row (no machineId, no hostname) to a hostname-keyed
    // identity at the same IP, migrating its shared key and collapsing the old row
    // without touching the cert pin at `upgraded.ip`.
    void upgradeLegacyIpRow(const QString& oldId, const models::DiscoveredServer& upgraded);

    struct UpdateAddressResult {
        bool ok = false;
        QString newId;
        // "" on success, else "notFound" | "conflict" | "pinConflict".
        QString errorToken;
    };
    // Updates an existing remembered satellite's IP/hostname, ports, and optional display name.
    // Migrates the TLS cert pin cleanly on IP change without overwriting an existing conflicting
    // pin, and migrates the shared pairing key when a legacy row's derived id changes.
    UpdateAddressResult updateSatelliteAddress(const QString& oldId, const QString& newIp,
                                               const QString& newHostname, int newHttpPort,
                                               int newUdpPort, const QString& newName,
                                               bool preserveOldPin = false);

    // Re-point ONLY already-remembered rows from a fresh scan. Never adds an
    // un-remembered satellite; a beacon without a machineId never re-points.
    void refreshFromDiscovery(const QList<models::DiscoveredServer>& discovered);

    void forgetSatellite(const QString& id, bool preservePin = false);

    std::optional<QString> satelliteSharedKey(const QString& id) const;
    void setSatelliteSharedKey(const QString& id, const QString& keyHex);
    // The satellite no longer takes the key (a terminal 401, close-notify(unpaired)): drops it,
    // leaving the row + cert pin, and keeps that it was refused until there is a new one.
    void refuseSatelliteSharedKey(const QString& id);
    bool isSatelliteSharedKeyRefused(const QString& id) const;

  private:
    // Refresh an existing STABLE row at the server's address in place. Returns
    // true if it handled the server.
    bool refreshKnownBox(const models::DiscoveredServer& server);
    QString collapseLegacyGhosts(const models::DiscoveredServer& server, const QString& id);
    void collapseLegacyIpRows(const models::DiscoveredServer& server, const QString& id);
    bool otherRememberedUsesIp(const QString& ip, const QString& excludeId) const;
    // The cert pin is keyed by IP, so it has to follow the box to a new address
    // without disturbing any sibling satellite still pinned at `oldIp`.
    void migratePinOnAddressChange(const std::optional<QString>& oldIp, const QString& newIp,
                                   const QString& movingId, bool preserveOldPin);

    std::shared_ptr<QSettings> settings_;
    std::unique_ptr<InstallIdentity> installIdentity_;
    std::unique_ptr<RememberedSatelliteRepository> satellites_;
    std::unique_ptr<SatelliteSharedKeyRepository> keys_;
    std::unique_ptr<SatellitePinRepository> pins_;
    std::unique_ptr<RememberedScreenGrantRepository> screenGrants_;
};

} // namespace dish::repository
