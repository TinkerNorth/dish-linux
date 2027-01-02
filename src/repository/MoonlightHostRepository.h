// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MoonlightHostRepository — the remembered Moonlight hosts, one JSON array in
// the shared connection-store QSettings (mirroring RememberedSatelliteRepository
// for the satellite family). A host row persists its pairing anchor — the
// server certificate PEM the pairing handshake verified — so later TLS
// connects pin against it, plus the user's per-host picks (app, emulated
// controller type).

#pragma once

#include "architecture/Repository.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"

#include <QHash>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace dish::repository {

struct MoonlightHost {
    // The host's serverinfo uuid — the stable identity a DHCP move keeps.
    QString uuid;
    QString name;
    QString address; // IP or hostname, as discovered or typed
    int httpPort = 47989;
    int httpsPort = 47984;
    // The pairing anchor. Empty means discovered-but-never-paired.
    QString serverCertPem;
    // The user's last app pick; empty until the first launch.
    QString lastAppId;
    QString lastAppName;
    // The host's last-used pick, kept so a fresh binding on this host starts
    // where the previous one did. The BINDING owns the type it sends; this is
    // the seed, not the authority.
    // moonproto::kControllerType*, or kControllerTypeAuto for "match the pad".
    int controllerType = moonproto::kControllerTypeAuto;
    // Auto-learned primary LAN MAC ("AA:BB:CC:DD:EE:FF") for Wake-on-LAN & LAN dedup.
    QString macAddress;
    // Detected software vendor token
    // ("apollo"|"vibepollo"|"sunshine"|"wolf"|"punktfunk"|"moonlight").
    QString vendor;
    // Apollo/Vibepollo per-host preferences.
    bool doubleRefresh = false;
    bool virtualDisplay = true;

    bool paired() const { return !serverCertPem.isEmpty(); }

    QJsonObject toJson() const;
    static std::optional<MoonlightHost> fromJson(const QJsonObject& obj);

    bool operator==(const MoonlightHost& o) const {
        return uuid == o.uuid && name == o.name && address == o.address && httpPort == o.httpPort &&
               httpsPort == o.httpsPort && serverCertPem == o.serverCertPem &&
               lastAppId == o.lastAppId && lastAppName == o.lastAppName &&
               controllerType == o.controllerType && macAddress == o.macAddress &&
               vendor == o.vendor && doubleRefresh == o.doubleRefresh &&
               virtualDisplay == o.virtualDisplay;
    }
    bool operator!=(const MoonlightHost& o) const { return !(*this == o); }
};

// One slot's standing Moonlight binding, kept across restarts. The slot id is the
// bridge's and the JSON fields dish-windows's, so both desktops write one record.
struct MoonlightBinding {
    QString slotId;
    QString hostUuid;
    int controllerType = moonproto::kControllerTypeAuto;
    // The pad as the bridge identifies it; empty in a record written before it existed.
    QString padIdentity;

    bool isValid() const { return !slotId.isEmpty() && !hostUuid.isEmpty(); }

    bool operator==(const MoonlightBinding& o) const {
        return slotId == o.slotId && hostUuid == o.hostUuid && controllerType == o.controllerType &&
               padIdentity == o.padIdentity;
    }
    bool operator!=(const MoonlightBinding& o) const { return !(*this == o); }

    QJsonObject toJson() const;
    static std::optional<MoonlightBinding> fromJson(const QJsonObject& obj);
};

// "Match the pad" sentinel for MoonlightHost::controllerType. Not a wire value:
// the session resolves it against the bound pad before CONTROLLER_ARRIVAL. One
// value across all three Dish clients, and deliberately not 0 — 0 is the wire's
// CONTROLLER_TYPE_UNKNOWN, which asks the HOST to pick and is a different
// promise. A record written with 0 migrates on read.
inline constexpr int kMoonlightControllerTypeAuto = moonproto::kControllerTypeAuto;

class MoonlightHostRepository : public arch::Repository<QString, MoonlightHost> {
  public:
    explicit MoonlightHostRepository(std::shared_ptr<QSettings> settings = nullptr,
                                     bool mixedStanding = false);

    // Insert-or-update keyed on uuid, preserving pairing/pick fields the caller
    // left empty (a re-discovery must not wipe the cert or the app choice).
    void upsert(const MoonlightHost& host);

    std::optional<MoonlightHost> get(const QString& uuid) const override;
    std::vector<MoonlightHost> all() const override;
    void put(const QString& uuid, const MoonlightHost& host) override;
    void remove(const QString& uuid) override;
    void clear() override;

    // True when any remembered host carries a pinned pairing certificate.
    bool hasPairedHosts() const;
    // Clears serverCertPem on every remembered host while preserving host
    // metadata (name, address, MAC, picks). Returns false without modifying
    // disk when QSettings is unreadable or holds corrupt JSON (X-15 safe).
    bool clearPairingTrust();

    // The standing bindings: an intent to drive a host, so it outlives the host being unreachable.
    std::vector<MoonlightBinding> bindings() const;
    std::optional<MoonlightBinding> binding(const QString& slotId) const;
    // A pad's slot id lasts one run. Records that name their pad wait under a key no pad of this
    // run can have until that pad appears again.
    void dropPadNumbers();
    void rememberBinding(const MoonlightBinding& binding);
    void forgetBinding(const QString& slotId);
    void forgetBindingsForHost(const QString& uuid);

  private:
    // Keyed by the storage key (the uuid), value stored verbatim — the
    // storage key is authoritative, mirroring RememberedSatelliteRepository.
    // Callers hold mutex_. Readers return nullopt on QSettings error or corrupt
    // JSON so writers refuse to clobber stored pairings/bindings.
    std::optional<QHash<QString, MoonlightHost>> load() const;
    void store(const QHash<QString, MoonlightHost>& hosts);
    std::optional<std::vector<MoonlightBinding>> loadBindings() const;
    void storeBindings(const std::vector<MoonlightBinding>& bindings);

    std::shared_ptr<QSettings> settings_;
    bool mixedStanding_ = false;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
