// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/WifiConnectionManager.h"

#include "Network/WifiConnectionHelpers.h"

#include "Models/CatalogAdapters.h"
#include "Network/PairingOutcome.h"
#include "core/Bits.h"
#include "core/net/Tofu.h"
#include "source/net/HostAddressParser.h"
#include "core/reducer/Backoff.h"
#include "core/reducer/CloseNotify.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/LateSlotConverge.h"
#include "core/util/Hex.h"
#include "core/wire/SessionCrypto.h"
#include "source/connection/DiscoveryGateway.h"
#include "source/connection/LANDiscovery.h"
#include "source/connection/MdnsDiscovery.h"
#include "source/http/SatelliteTlsVerifier.h"

#include <QAbstractSocket>
#include <QCoreApplication>
#include <QDateTime>
#include <QHostAddress>
#include <QHostInfo>
#include <QLoggingCategory>
#include <QMap>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <QtGlobal>

#include <algorithm>
#include <unordered_set>
#include <variant>

namespace dish::net {

Q_LOGGING_CATEGORY(lcNet, "dish.net", QtInfoMsg)

namespace {

ConnectionEvent makeError(const QString& msg) { return {ConnectionEventKind::Error, {}, msg}; }

ConnectionEvent pairingRequired(const models::DiscoveredServer& s) {
    return {ConnectionEventKind::PairingRequired, s, {}};
}

} // namespace

WifiConnectionManager::WifiConnectionManager(ConnectionStore* store,
                                             const source::PriorityRequester* priority,
                                             QObject* parent, ScanFn scan)
    : QObject(parent), store_(store), http_(new HTTPClient(this)), priority_(priority),
      scan_(std::move(scan)) {
    discoveryMailbox_->owner = this;
    deviceId_ = store_->getOrCreateDeviceId();
    deviceName_ = QHostInfo::localHostName();
    if (deviceName_.isEmpty()) { deviceName_ = QStringLiteral("Linux"); }
    // TOFU on every HTTPS call, pairing included, keyed by host to match the
    // ConnectionStore pin-migration convention: the first pair pins, and every
    // later call must present the pinned cert. The verifier holds the pin store
    // by reference, so the store must outlive this manager.
    http_->setPinVerifier(
        http::pinVerifierOver(store_->facade().pins(),
                              [this](const QString& host) { return pinGuardsAPairingAt(host); }));
}

bool WifiConnectionManager::pinGuardsAPairingAt(const QString& host,
                                                const QString& excludeId) const {
    for (auto* conn : connections_) {
        if (!excludeId.isEmpty() && conn->id() == excludeId) { continue; }
        if (conn->server().ip != host) { continue; }
        if (store_->sharedKey(conn->id()).has_value()) { return true; }
    }
    for (const auto& r : store_->remembered()) {
        if (!excludeId.isEmpty() && r.id == excludeId) { continue; }
        if (r.ip != host) { continue; }
        if (store_->sharedKey(r.id).has_value()) { return true; }
    }
    return false;
}

std::optional<models::DiscoveredServer>
WifiConnectionManager::resolveKnownServer(const QString& id) const {
    auto findDiscovered = [&]() -> std::optional<models::DiscoveredServer> {
        for (const auto& s : discovered_) {
            if (s.id() == id) { return s; }
        }
        return std::nullopt;
    };

    if (const auto* conn = connections_.value(id, nullptr)) {
        models::DiscoveredServer server = conn->server();
        if (const auto disc = findDiscovered()) {
            const bool idle =
                conn->state() == SessionState::Idle || conn->state() == SessionState::Stale;
            if (idle && server.hostname.isEmpty() && !disc->ip.isEmpty() && server.ip != disc->ip) {
                server.ip = disc->ip;
                server.httpPort = disc->httpPort;
                server.pairPort = disc->pairPort;
            }
            if (server.name.isEmpty()) { server.name = disc->name; }
            if (server.udpPort == models::kDefaultUdpPort &&
                disc->udpPort != models::kDefaultUdpPort) {
                server.udpPort = disc->udpPort;
            }
        }
        return server;
    }

    if (const auto r = rememberedRowFor(id)) {
        models::DiscoveredServer server = r->toDiscovered();
        if (const auto disc = findDiscovered()) {
            if (server.hostname.isEmpty() && !disc->ip.isEmpty() && server.ip != disc->ip) {
                server.ip = disc->ip;
                server.httpPort = disc->httpPort;
                server.pairPort = disc->pairPort;
            } else if (server.ip.isEmpty() && !disc->ip.isEmpty()) {
                server.ip = disc->ip;
            }
            if (server.name.isEmpty()) { server.name = disc->name; }
            if (server.udpPort == models::kDefaultUdpPort &&
                disc->udpPort != models::kDefaultUdpPort) {
                server.udpPort = disc->udpPort;
            }
        }
        return server;
    }

    return findDiscovered();
}

WifiConnectionManager::~WifiConnectionManager() {
    // This loop exists to tear down live sessions, not to announce anything —
    // and by the time it runs there is nobody left who can safely listen.
    //
    // The manager is a QObject CHILD of AppModel, so it is deleted from
    // ~QObject's deleteChildren(), which is after every AppModel member has
    // already been destroyed — ConnectionStore among them. markDisconnected()
    // emits WifiConnection::changed, the manager relays it as poolChanged, and
    // ConnectionHub::rebuild() then reads through the store's freed
    // unique_ptr<RememberedSatelliteRepository>. That was an access violation on
    // every single exit (0xC0000005, crash.dmp written by the handler, so it
    // looked like a clean quit from outside).
    //
    // Blocking the source signal is the fix that does not depend on which
    // collaborator happens to die first. ~WifiConnection blocks for itself too,
    // which is what covers the connections this loop cannot see: forget() takes
    // one out of the map and leaves it on deleteLater, still a child of this
    // manager and still destroyed from the same deleteChildren() pass.
    if (discoveryCancel_) {
        discoveryCancel_->store(true, std::memory_order_relaxed);
        discoveryCancel_.reset();
    }
    ++discoveryGeneration_;
    {
        std::lock_guard<std::mutex> lock(discoveryMailbox_->mtx);
        discoveryMailbox_->owner = nullptr;
        discoveryMailbox_->pendingResults.reset();
    }
    for (auto& worker : discoveryWorkers_) {
        if (worker.thread.joinable()) { worker.thread.join(); }
    }
    discoveryWorkers_.clear();
    for (auto* c : connections_) {
        const QSignalBlocker block(c);
        c->markDisconnected();
    }
}

void WifiConnectionManager::stopDiscovery() {
    if (discoveryCancel_) {
        discoveryCancel_->store(true, std::memory_order_relaxed);
        discoveryCancel_.reset();
    }
    ++discoveryGeneration_;
    if (scanning_) {
        scanning_ = false;
        emit scanningChanged();
    }
}

void WifiConnectionManager::applyDiscoveryForTest(const QList<models::DiscoveredServer>& servers) {
    applyDiscoveryResults(servers);
}

void WifiConnectionManager::applyDiscoveryResults(const QList<models::DiscoveredServer>& next) {
    QHash<QString, models::DiscoveredServer> mergedById;
    for (const auto& s : discovered_) {
        const QString sid = s.id();
        if (!sid.isEmpty()) { mergedById.insert(sid, s); }
    }
    std::vector<std::string> seenIds;
    seenIds.reserve(static_cast<std::size_t>(next.size()));
    for (const auto& s : next) {
        const QString sid = s.id();
        if (sid.isEmpty()) { continue; }
        mergedById.insert(sid, s);
        seenIds.push_back(sid.toStdString());
    }
    std::unordered_set<std::string> pinnedIds;
    for (const QString& pid : pairingInFlight_) { pinnedIds.insert(pid.toStdString()); }
    if (reversePhase_ == ReversePairingPhase::AwaitingApproval && reverseServer_.isValid()) {
        pinnedIds.insert(reverseServer_.id().toStdString());
    }
    const auto pruned = reducer::advanceDiscoveryGrace(discoveredMisses_, seenIds, pinnedIds);
    for (const auto& pid : pruned) { mergedById.remove(QString::fromStdString(pid)); }
    QList<models::DiscoveredServer> nextDiscovered = mergedById.values();
    std::sort(nextDiscovered.begin(), nextDiscovered.end(),
              [](const models::DiscoveredServer& a, const models::DiscoveredServer& b) {
                  return a.id() < b.id();
              });

    const bool hostsChanged = !reducer::discoveredHostListsEqual(
        satelliteSignatures(discovered_, *store_), satelliteSignatures(nextDiscovered, *store_));
    discovered_ = std::move(nextDiscovered);
    auto hasConflictingGuardedPin = [&](const models::DiscoveredServer& server) {
        const QString sid = server.id();
        const auto existingRow = rememberedRowFor(sid);
        if (!existingRow.has_value() || existingRow->ip == server.ip) { return false; }
        const auto oldPin = store_->facade().pins().pinnedFingerprint(existingRow->ip);
        const auto targetPin = store_->facade().pins().pinnedFingerprint(server.ip);
        return oldPin.has_value() && targetPin.has_value() &&
               targetPin->compare(*oldPin, Qt::CaseInsensitive) != 0 &&
               pinGuardsAPairingAt(server.ip, sid);
    };
    bool movedServer = false;
    for (const auto& server : discovered_) {
        if (hasConflictingGuardedPin(server)) { continue; }
        if (auto* conn = connections_.value(server.id(), nullptr)) {
            if (conn->state() == SessionState::Idle || conn->state() == SessionState::Stale) {
                const auto& cur = conn->server();
                if (cur.ip != server.ip || cur.name != server.name ||
                    cur.udpPort != server.udpPort || cur.httpPort != server.httpPort ||
                    cur.pairPort != server.pairPort) {
                    models::DiscoveredServer merged = server;
                    if (merged.hostname.isEmpty() && !cur.hostname.isEmpty()) {
                        merged.hostname = cur.hostname;
                    }
                    if (merged.udpPort == models::kDefaultUdpPort &&
                        cur.udpPort != models::kDefaultUdpPort) {
                        merged.udpPort = cur.udpPort;
                    }
                    if (cur.ip != merged.ip || cur.name != merged.name ||
                        cur.udpPort != merged.udpPort || cur.httpPort != merged.httpPort ||
                        cur.pairPort != merged.pairPort) {
                        movedServer = true;
                        conn->updateServer(merged);
                    }
                }
            }
        }
    }
    // Persist a moved satellite's new IP BEFORE autoReconnectAll / backoff retries,
    // and skip store work completely on empty or unchanged sweeps (D-83).
    // Never migrate a currently Live or Faltering session's IP/pin out from under it
    // (e.g. a LAN broadcast arriving while the box is Live over Tailscale).
    if (!discovered_.isEmpty() && (hostsChanged || movedServer)) {
        QList<models::DiscoveredServer> refreshCandidates;
        refreshCandidates.reserve(discovered_.size());
        for (const auto& server : discovered_) {
            if (hasConflictingGuardedPin(server)) { continue; }
            bool liveSessionActive = false;
            if (auto* conn = connections_.value(server.id(), nullptr)) {
                liveSessionActive =
                    conn->state() == SessionState::Live || conn->state() == SessionState::Faltering;
            }
            if (!liveSessionActive) {
                for (auto* conn : connections_) {
                    const bool active = conn->state() == SessionState::Live ||
                                        conn->state() == SessionState::Faltering;
                    if (active && conn->server().machineId.isEmpty() &&
                        conn->server().ip == server.ip &&
                        conn->server().udpPort == server.udpPort) {
                        liveSessionActive = true;
                        break;
                    }
                }
            }
            if (!liveSessionActive) { refreshCandidates.append(server); }
        }
        if (!refreshCandidates.isEmpty()) {
            QSet<QString> rememberedBefore;
            for (const auto& r : store_->remembered()) { rememberedBefore.insert(r.id); }
            store_->refreshFromDiscovery(refreshCandidates);
            QSet<QString> rememberedAfter;
            for (const auto& r : store_->remembered()) { rememberedAfter.insert(r.id); }
            // Retire any legacy connection entry collapsed into a stable mid: row.
            for (const QString& oldId : rememberedBefore) {
                if (rememberedAfter.contains(oldId)) { continue; }
                if (auto* oldConn = connections_.value(oldId, nullptr)) {
                    if (oldConn->state() != SessionState::Live &&
                        oldConn->state() != SessionState::Faltering) {
                        retireConnection(oldId);
                    }
                }
            }
        }
    }
    if (hostsChanged || movedServer) {
        autoReconnectAll();
        emit discoveredChanged();
    }
}

// Stays long because the scan and what is done with its result belong together: the relearn
// order in the finished handler (store first, then the live connections, then the reconnect) is
// the point, and it reads against the scan that produced the list.
void WifiConnectionManager::startDiscovery(bool force) {
    if (scanning_) {
        if (!force) { return; }
        if (discoveryCancel_) { discoveryCancel_->store(true, std::memory_order_relaxed); }
    } else {
        scanning_ = true;
        emit scanningChanged();
    }
    reapFinishedDiscoveryWorkers();
    const std::uint64_t gen = ++discoveryGeneration_;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    discoveryCancel_ = cancel;
    auto done = std::make_shared<std::atomic<bool>>(false);
    const ScanFn scan = scan_;
    discoveryWorkers_.push_back(DiscoveryWorker{
        done, std::thread([mailbox = discoveryMailbox_, cancel, done, gen, scan] {
            QList<models::DiscoveredServer> merged;
            if (scan) {
                merged = scan(cancel.get());
            } else {
                QList<models::DiscoveredServer> mdns;
                std::thread mdnsThread([&mdns, cancel] {
                    mdns = MdnsDiscovery::discover(MdnsDiscovery::kDefaultTimeoutMs, cancel.get());
                });
                const QList<models::DiscoveredServer> beacon = LANDiscovery::discover(
                    LANDiscovery::kDefaultPort, LANDiscovery::kDefaultTimeoutMs, cancel.get());
                mdnsThread.join();
                merged = DiscoveryGateway::mergeDiscovered(beacon, mdns);
                qInfo("discovery scan: broadcast=%lld mdns=%lld merged=%lld",
                      static_cast<long long>(beacon.size()), static_cast<long long>(mdns.size()),
                      static_cast<long long>(merged.size()));
            }
            {
                std::lock_guard<std::mutex> lock(mailbox->mtx);
                if (mailbox->owner != nullptr && gen >= mailbox->pendingGen) {
                    mailbox->pendingGen = gen;
                    mailbox->pendingResults = merged;
                    QMetaObject::invokeMethod(mailbox->owner, "drainPendingDiscovery",
                                              Qt::QueuedConnection);
                }
            }
            done->store(true, std::memory_order_release);
        })});
}

void WifiConnectionManager::reapFinishedDiscoveryWorkers() {
    auto it = discoveryWorkers_.begin();
    while (it != discoveryWorkers_.end()) {
        if (it->done != nullptr && it->done->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) { it->thread.join(); }
            it = discoveryWorkers_.erase(it);
        } else {
            ++it;
        }
    }
}

void WifiConnectionManager::drainPendingDiscovery() {
    reapFinishedDiscoveryWorkers();
    std::uint64_t gen = 0;
    std::optional<QList<models::DiscoveredServer>> next;
    {
        std::lock_guard<std::mutex> lock(discoveryMailbox_->mtx);
        gen = discoveryMailbox_->pendingGen;
        next = std::move(discoveryMailbox_->pendingResults);
        discoveryMailbox_->pendingResults.reset();
    }
    if (!next.has_value() || gen != discoveryGeneration_) { return; }
    scanning_ = false;
    applyDiscoveryResults(*next);
    emit scanningChanged();
}

void WifiConnectionManager::wireSlotSync(WifiConnection* conn) {
    const QString id = conn->id();
    // Converging via the per-controller routes keeps the session and UDP keys
    // from churning over a toggle.
    QObject::connect(conn, &WifiConnection::slotChanged, this,
                     [this, id](const QString& slotId) { syncSlot(id, slotId); });
    QObject::connect(conn, &WifiConnection::slotsBatchChanged, this, [this, id] {
        auto* const target = connections_.value(id, nullptr);
        if (target == nullptr || target->state() != SessionState::Live) { return; }
        reconcile(target, target->server());
    });
    QObject::connect(conn, &WifiConnection::slotRemoved, this,
                     [this, id](int ctrlIdx) { deleteSlot(id, ctrlIdx); });
}

WifiConnection* WifiConnectionManager::ensureConnection(const models::DiscoveredServer& server) {
    const auto id = WifiConnection::idFor(server);
    if (auto* existing = connections_.value(id, nullptr)) { return existing; }
    auto* conn = new WifiConnection(id, server, this);
    conn->setClientReaper(reaper_);
    connections_.insert(id, conn);
    QObject::connect(conn, &WifiConnection::changed, this, &WifiConnectionManager::poolChanged);
    QObject::connect(conn, &WifiConnection::telemetryChanged, this,
                     &WifiConnectionManager::poolTelemetryChanged);
    QObject::connect(conn, &WifiConnection::hostControllerAudioChanged, this,
                     [this, id] { emit hostControllerAudioChanged(id); });
    QObject::connect(conn, &WifiConnection::screenGrantChanged, this,
                     [this, id] { emit screenGrantChanged(id); });
    QObject::connect(conn, &WifiConnection::screenEpochChanged, this,
                     [this, id](std::uint32_t epoch) { emit screenEpochChanged(id, epoch); });
    QObject::connect(conn, &WifiConnection::errorOccurred, this,
                     [this](const QString& msg) { emit connectionEvent(makeError(msg)); });
    wireSlotSync(conn);
    emit poolChanged();
    return conn;
}

std::optional<WifiConnectionManager::Credentials>
WifiConnectionManager::credentialsFor(const QString& id) const {
    const auto keyHex = store_->sharedKey(id);
    if (!keyHex.has_value() || keyHex->size() != 64) { return std::nullopt; }
    const auto keyBytes = util::fromHex(keyHex->toStdString());
    if (!keyBytes || keyBytes->size() != 32) { return std::nullopt; }
    Credentials creds;
    std::copy_n(keyBytes->begin(), 32, creds.pairingKey.begin());
    creds.proof = QString::fromStdString(
        wire::computeHmacProof(creds.pairingKey.data(), deviceId_.toStdString()));
    return creds;
}

bool WifiConnectionManager::refusesAddress(const models::DiscoveredServer& server,
                                           ConnectIntent intent) {
    const std::string host = server.ip.toStdString();
    // The satellite binds IPv4 only, for REST, the controller link and discovery alike. Both
    // refusals stay quiet for a silent intent, as every background failure does.
    if (isIpv6Address(host)) {
        emitErrorIfUserInitiated(intent, ipv6Msg());
        return true;
    }
    // Satellites are LAN-only by definition, so a public literal here means a
    // spoofed beacon or a poisoned remembered entry. Dialing it would leak the
    // deviceId and hmacProof to an arbitrary internet host.
    if (!isPrivateHostLiteral(host)) {
        emitErrorIfUserInitiated(intent,
                                 util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, server.ip));
        return true;
    }
    return false;
}

void WifiConnectionManager::clearForUserAction(const QString& id) {
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
    heldByUser_.remove(id);
}

void WifiConnectionManager::setDeviceName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (!trimmed.isEmpty()) {
        deviceName_ = trimmed;
        return;
    }
    deviceName_ = QHostInfo::localHostName();
    if (deviceName_.isEmpty()) { deviceName_ = QStringLiteral("Linux"); }
}

void WifiConnectionManager::connectToAddress(const QString& host, int httpPort, int udpPort) {
    connectCustomAddress(host, httpPort, udpPort, {});
}

reducer::SatelliteTrust WifiConnectionManager::trust(const QString& id) const {
    if (id.isEmpty()) { return reducer::SatelliteTrust::NotPaired; }
    if (store_->isKeyRefused(id)) { return reducer::SatelliteTrust::Refused; }
    return credentialsFor(id).has_value() ? reducer::SatelliteTrust::Paired
                                          : reducer::SatelliteTrust::NotPaired;
}

bool WifiConnectionManager::isHeld(const QString& id, ConnectIntent intent) const {
    if (intent == ConnectIntent::UserInitiated) { return false; }
    return heldByUser_.contains(id) || trust(id) != reducer::SatelliteTrust::Paired;
}

bool WifiConnectionManager::isRemembered(const QString& id) const {
    return rememberedRowFor(id).has_value();
}

std::optional<models::RememberedWifi>
WifiConnectionManager::rememberedRowFor(const QString& id) const {
    for (const auto& r : store_->remembered()) {
        if (r.id == id) { return r; }
    }
    return std::nullopt;
}

bool WifiConnectionManager::anyOtherConnectionUsesIp(const QString& ip,
                                                     const QString& excludeId) const {
    if (ip.isEmpty()) { return false; }
    for (auto* other : connections_) {
        if (other->id() != excludeId && other->server().ip == ip) { return true; }
    }
    return false;
}

bool WifiConnectionManager::anyOtherSatelliteUsesIp(const QString& ip,
                                                    const QString& excludeId) const {
    if (ip.isEmpty()) { return false; }
    if (anyOtherConnectionUsesIp(ip, excludeId)) { return true; }
    for (const auto& r : store_->remembered()) {
        if (r.id != excludeId && r.ip == ip) { return true; }
    }
    return false;
}

void WifiConnectionManager::retireConnection(const QString& id) {
    const std::uint64_t nextRetryGen = retryGeneration_.value(id, 0) + 1;
    retryGeneration_.insert(id, nextRetryGen);
    reconnectLookupGen_.remove(id);
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
    heldByUser_.remove(id);
    clearSessionRequests(id);
    transientCustomConnections_.remove(id);
    if (auto* taken = connections_.take(id)) {
        const QSignalBlocker block(taken);
        taken->markDisconnected();
        taken->deleteLater();
        emit poolChanged();
    }
}

void WifiConnectionManager::beginSessionOrPair(WifiConnection* conn,
                                               const models::DiscoveredServer& server,
                                               ConnectIntent intent) {
    const bool hasKey = credentialsFor(conn->id()).has_value();
    conn->applySessionEvent(reducer::session_event::Connect{
        intent == ConnectIntent::UserInitiated ? reducer::ConnectIntent::UserInitiated
                                               : reducer::ConnectIntent::AutoReconnect,
        !hasKey});
    conn->markConnecting();
    if (hasKey) {
        openSession(conn, server, intent);
    } else {
        pairAndConnect(conn, server);
    }
}

void WifiConnectionManager::connectResolved(const models::DiscoveredServer& server,
                                            ConnectIntent intent) {
    if (refusesAddress(server, intent)) { return; }
    const QString id = WifiConnection::idFor(server);
    if (isHeld(id, intent)) { return; }
    const bool isSilent = intent != ConnectIntent::UserInitiated;
    // Keep the last-known-good remembered IP on `conn` until the handshake at a new
    // address actually succeeds, so an unreachable or mismatched IP never corrupts
    // the connection record or pin-guard ownership.
    const auto remembered = rememberedRowFor(id);
    const bool ipChangedFromRemembered = remembered.has_value() && remembered->ip != server.ip;
    auto* conn = ensureConnection(ipChangedFromRemembered ? remembered->toDiscovered() : server);
    if (!isSilent) { clearForUserAction(conn->id()); }
    if (conn->state() == SessionState::Live || conn->state() == SessionState::Linking) {
        if (!ipChangedFromRemembered) { conn->updateServer(server); }
        return;
    }
    if (!ipChangedFromRemembered) { conn->updateServer(server); }
    beginSessionOrPair(conn, server, intent);
}

void WifiConnectionManager::connectTo(const models::DiscoveredServer& server,
                                      ConnectIntent intent) {
    const QString hostname = server.hostname.trimmed();
    if (hostname.isEmpty()) {
        connectResolved(server, intent);
        return;
    }

    const QString id = WifiConnection::idFor(server);
    if (isHeld(id, intent)) { return; }
    const bool isSilent = intent != ConnectIntent::UserInitiated;

    const auto remembered = rememberedRowFor(id);
    const bool ipChangedFromRemembered = remembered.has_value() && remembered->ip != server.ip;
    auto* conn = ensureConnection(ipChangedFromRemembered ? remembered->toDiscovered() : server);
    if (!isSilent) { clearForUserAction(conn->id()); }
    if (conn->state() == SessionState::Live || conn->state() == SessionState::Linking) {
        if (!ipChangedFromRemembered) { conn->updateServer(server); }
        return;
    }
    if (!ipChangedFromRemembered) { conn->updateServer(server); }
    conn->markConnecting();

    const std::uint64_t gen = ++nextReconnectLookupGen_;
    reconnectLookupGen_.insert(id, gen);
    const QPointer<WifiConnection> sentOn(conn);

    lookupHost(hostname, [this, id, sentOn, server, hostname, intent, gen](const QStringList& addrs,
                                                                           const QString&) {
        if (reconnectLookupGen_.value(id, 0) != gen) { return; }
        auto* c = replyTarget(id, sentOn);
        if (c == nullptr || c->state() != SessionState::Linking) { return; }

        std::vector<std::string> stdAddrs;
        stdAddrs.reserve(static_cast<std::size_t>(addrs.size()));
        for (const QString& a : addrs) { stdAddrs.push_back(a.toStdString()); }
        const auto policy = selectResolvedSatelliteIpv4(stdAddrs);

        switch (policy.verdict) {
        case ResolvedAddressVerdict::AcceptedPrivateIpv4: {
            models::DiscoveredServer resolved = server;
            resolved.ip = QString::fromStdString(policy.resolvedIpv4);
            // Do NOT persist `resolved.ip` or migrate the TLS pin before TLS verification
            // and session establishment succeed: openSession verifies against the existing
            // pin and startSession commits the new IP + migrated pin only after proof.
            beginSessionOrPair(c, resolved, intent);
            return;
        }
        case ResolvedAddressVerdict::RefusedNonLocalIpv4:
            if (intent == ConnectIntent::UserInitiated) {
                c->markDisconnected();
                emitErrorIfUserInitiated(
                    intent, util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, hostname));
            } else {
                c->markStale();
                scheduleRetry(server, intent, reducer::TransportFailure::Other);
            }
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            if (intent == ConnectIntent::UserInitiated) {
                c->markDisconnected();
                emitErrorIfUserInitiated(
                    intent, util::localizedCopy(util::CopyKey::WifiHostIpv6Only, hostname));
            } else {
                c->markStale();
                scheduleRetry(server, intent, reducer::TransportFailure::Other);
            }
            return;
        case ResolvedAddressVerdict::Unresolved: {
            const std::string fallbackIp = server.ip.toStdString();
            if (!server.ip.isEmpty() && !isIpv6Address(fallbackIp) &&
                isPrivateHostLiteral(fallbackIp)) {
                beginSessionOrPair(c, server, intent);
                return;
            }
            if (intent == ConnectIntent::UserInitiated) {
                c->markDisconnected();
                emitErrorIfUserInitiated(
                    intent, util::localizedCopy(util::CopyKey::WifiHostUnresolved, hostname));
            } else {
                c->markStale();
                scheduleRetry(server, intent, reducer::TransportFailure::Unreachable);
            }
            return;
        }
        }
    });
}

void WifiConnectionManager::pairAndConnect(WifiConnection* conn,
                                           const models::DiscoveredServer& server) {
    if (store_->facade().installIdentity().isMixedStanding()) {
        conn->markDisconnected();
        const QString msg = installIdentityResetIncompleteMsg();
        if (!finishCustomFailure(conn->id(), msg)) { emit connectionEvent(makeError(msg)); }
        return;
    }
    const QString id = conn->id();
    const auto sentOn = QPointer<WifiConnection>(conn);
    pairingInFlight_.insert(id);
    emit pairingInFlightChanged();
    const int offered = conn->offeredProtocolVersion();
    HTTPClient::PinVerifier peerCheck = [this, id, sentOn](const QString& host,
                                                           const QByteArray& certDer,
                                                           bool& pinMismatch) -> bool {
        auto* current = replyTarget(id, sentOn);
        if (current == nullptr || current->state() != SessionState::Linking) { return false; }
        auto base = http::pinVerifierOver(
            store_->facade().pins(), [this](const QString& h) { return pinGuardsAPairingAt(h); });
        return base(host, certDer, pinMismatch);
    };
    http_->pair(
        server.ip, server.pairPort, deviceId_, deviceName_, QString(), QString(), offered,
        [this, id, sentOn, server, offered](const models::PairResponse& response,
                                            bool pinMismatch) {
            onConnectPairReply(id, sentOn, server, offered,
                               PairingOutcome::classify(response, pinMismatch));
        },
        std::move(peerCheck));
}

// The pair a user's connect starts with when no key is on file, sent without a PIN.
void WifiConnectionManager::onConnectPairReply(const QString& id,
                                               const QPointer<WifiConnection>& sentOn,
                                               const models::DiscoveredServer& server, int offered,
                                               const PairingOutcome::Arm& outcome) {
    constexpr ConnectIntent kIntent = ConnectIntent::UserInitiated;
    endPairingRequest(id, sentOn);
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr || conn->state() != SessionState::Linking) { return; }
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                if (store_->facade().installIdentity().isMixedStanding()) {
                    conn->markDisconnected();
                    const QString msg = installIdentityResetIncompleteMsg();
                    if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
                    return;
                }
                const bool wasPaired = store_->sharedKey(id).has_value();
                store_->setSharedKey(arm.sharedKeyHex, id);
                transientCustomConnections_.remove(id);
                openSession(conn, server, kIntent, /*enforceOldIpPin=*/wasPaired);
            } else if constexpr (std::is_same_v<T, PairingOutcome::AuthRequired> ||
                                 std::is_same_v<T, PairingOutcome::Pending> ||
                                 std::is_same_v<T, PairingOutcome::PairingWindowClosed>) {
                // First-time pair, or the server forgot us.
                conn->updateServer(server);
                conn->markDisconnected();
                finishCustomSuccess(id, /*pairingStarted=*/true);
                emit connectionEvent(pairingRequired(server));
            } else if constexpr (std::is_same_v<T, PairingOutcome::RateLimited>) {
                conn->markDisconnected();
                const QString msg = reverseRateLimitedMsg(arm.retryAfterSec);
                if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                if (lowerOfferOrFail(conn, kIntent, offered, arm.supported, arm.supportedMin)) {
                    pairAndConnect(conn, server);
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                conn->markDisconnected();
                if (!finishCustomFailure(id, identityChangedMsg())) {
                    emitErrorIfUserInitiated(kIntent, identityChangedMsg());
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                conn->markDisconnected();
                const QString msg = unreachableMsgFor(arm.failure);
                if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
            }
        },
        outcome);
}

void WifiConnectionManager::openSession(WifiConnection* conn,
                                        const models::DiscoveredServer& server,
                                        ConnectIntent intent, bool enforceOldIpPin) {
    const QString id = conn->id();
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) {
        // The pairing left a key that is none. The satellite refused nothing.
        conn->markDisconnected();
        if (intent != ConnectIntent::UserInitiated || !finishCustomFailure(id, rePairMsg())) {
            emitErrorIfUserInitiated(intent, rePairMsg());
        }
        return;
    }

    const int offered = conn->offeredProtocolVersion();
    const auto prevRow = rememberedRowFor(id);
    std::optional<QString> expectedOldPin;
    if (enforceOldIpPin && prevRow.has_value() && !prevRow->ip.isEmpty() &&
        prevRow->ip != server.ip) {
        expectedOldPin = store_->facade().pins().pinnedFingerprint(prevRow->ip);
        if (expectedOldPin.has_value()) {
            const auto targetPin = store_->facade().pins().pinnedFingerprint(server.ip);
            if (targetPin.has_value() &&
                targetPin->compare(*expectedOldPin, Qt::CaseInsensitive) != 0 &&
                pinGuardsAPairingAt(server.ip, id)) {
                // Refuse BEFORE dialing: target IP already guards a DIFFERENT paired
                // satellite, so migrating or trusting its pin would leak credentials.
                onSessionRefused(conn, server, intent, offered,
                                 reducer::RestVerdict::IdentityChanged, {});
                return;
            }
        }
    }

    const auto descriptors = conn->desiredDescriptors();
    // Lets the reply converge slot changes that raced the round-trip.
    // NOT const: a const capture is copied rather than moved into the
    // std::function, and that copy can throw out of the closure's move ctor.
    auto sentDescriptors = descriptorsToDesired(descriptors);

    const auto sentOn = QPointer<WifiConnection>(conn);
    HTTPClient::PinVerifier peerCheck;
    if (expectedOldPin.has_value()) {
        const std::string expectedHex = expectedOldPin->toStdString();
        peerCheck = [this, id, sentOn, expectedHex](const QString&, const QByteArray& certDer,
                                                    bool& pinMismatch) -> bool {
            auto* current = replyTarget(id, sentOn);
            if (current == nullptr || current->state() != SessionState::Linking) { return false; }
            if (certDer.isEmpty()) { return false; }
            const std::string observed =
                sha256FingerprintHex(reinterpret_cast<const std::uint8_t*>(certDer.constData()),
                                     static_cast<std::size_t>(certDer.size()));
            if (tofuVerdict(expectedHex, observed) == TofuVerdict::Match) { return true; }
            pinMismatch = true;
            return false;
        };
    } else {
        peerCheck = [this, id, sentOn](const QString& host, const QByteArray& certDer,
                                       bool& pinMismatch) -> bool {
            auto* current = replyTarget(id, sentOn);
            if (current == nullptr || current->state() != SessionState::Linking) { return false; }
            auto base = http::pinVerifierOver(store_->facade().pins(), [this](const QString& h) {
                return pinGuardsAPairingAt(h);
            });
            return base(host, certDer, pinMismatch);
        };
    }

    const bool askScreen = asksForScreen(*conn, offered);
    http_->putSession(
        server.ip, server.httpPort, deviceId_, deviceName_, creds->proof, descriptors,
        conn->wantsMouseControl(), offered,
        [this, id, sentOn, server, intent, offered, askScreen, enforceOldIpPin,
         pairingKey = creds->pairingKey,
         sentDescriptors](const models::SessionResponse& resp, bool pinMismatch) {
            onSessionReply(id, sentOn, server, intent, offered, askScreen, enforceOldIpPin,
                           pairingKey, sentDescriptors, resp, pinMismatch);
        },
        std::move(peerCheck), askScreen, handheldFormFactor_);
}

std::optional<WifiConnectionManager::SessionMaterial>
WifiConnectionManager::sessionMaterialFrom(const models::SessionResponse& resp,
                                           const std::array<std::uint8_t, 32>& pairingKey) {
    if (!resp.token.has_value() || !resp.sessionSalt.has_value()) { return std::nullopt; }
    const auto tok = util::fromHex(resp.token->toStdString());
    const auto salt = util::fromHex(resp.sessionSalt->toStdString());
    const bool saltOk = salt.has_value() && (salt->size() == wire::kSessionSaltSize ||
                                             salt->size() == wire::kSessionSaltSizeV7);
    if (!tok || tok->size() != 4 || !saltOk) { return std::nullopt; }
    SessionMaterial m;
    std::copy_n(tok->begin(), 4, m.token.begin());
    const std::uint32_t tokenBe = bits::loadBe32(m.token.data());
    wire::deriveSessionKeyEx(pairingKey.data(), salt->data(), salt->size(), tokenBe,
                             m.sessionKey.data());
    return m;
}

void WifiConnectionManager::onSessionReply(const QString& id,
                                           const QPointer<WifiConnection>& sentOn,
                                           const models::DiscoveredServer& server,
                                           ConnectIntent intent, int offered, bool askedForScreen,
                                           bool enforceOldIpPin,
                                           const std::array<std::uint8_t, 32>& pairingKey,
                                           const std::vector<reducer::DesiredSlot>& sentDescriptors,
                                           const models::SessionResponse& resp, bool pinMismatch) {
    // Forgotten while the PUT was out, or forgotten and paired afresh: a session started now would
    // bring back what the user removed, or land on a newer attempt it does not belong to.
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr) { return; }
    if (conn->state() != SessionState::Linking) {
        handBackLateGrant(id, server, resp);
        return;
    }
    const auto verdict = reducer::classifyRest(restReplyOf(resp, pinMismatch));
    if (verdict != reducer::RestVerdict::Ok || !resp.connectionId || !resp.token ||
        !resp.sessionSalt) {
        onSessionRefused(conn, server, intent, offered, verdict, resp);
        return;
    }
    // Malformed material degrades like a refused connect, never a crash.
    const auto material = sessionMaterialFrom(resp, pairingKey);
    if (!material.has_value()) {
        onGrantUnusable(conn, server, intent, *resp.connectionId);
        return;
    }
    auto client = std::make_shared<SatelliteClient>();
    client->setPriorityRequester(priority_);
    const bool socketOpened = client->openSocket(server.ip.toStdString(), server.udpPort);
    if (!socketOpened) {
        onGrantUnusable(conn, server, intent, *resp.connectionId);
        return;
    }
    startSession(conn, server, client, *resp.connectionId, resp, *material, askedForScreen,
                 enforceOldIpPin);
    convergeLateSlots(conn, sentDescriptors);
}

// Handed straight back, or the satellite holds the slot until its own timeout. No retry, even for a
// silent intent: it would be granted the same session and fail the same way.
void WifiConnectionManager::onGrantUnusable(WifiConnection* conn,
                                            const models::DiscoveredServer& server,
                                            ConnectIntent intent, const QString& connectionId) {
    const QString id = conn->id();
    conn->markDisconnected();
    releaseSession(id, server, connectionId);
    if (intent != ConnectIntent::UserInitiated || !finishCustomFailure(id, linkFailedMsg())) {
        emitErrorIfUserInitiated(intent, linkFailedMsg());
    }
}

// Each refusal has its own way out. An Ok arrives here only when it is missing part of the session.
void WifiConnectionManager::onSessionRefused(WifiConnection* conn,
                                             const models::DiscoveredServer& server,
                                             ConnectIntent intent, int offered,
                                             reducer::RestVerdict verdict,
                                             const models::SessionResponse& resp) {
    conn->applySessionEvent(reducer::session_event::RestClassified{verdict});
    switch (verdict) {
    case reducer::RestVerdict::Unauthorized:
        // The peer already passed TLS pin verification at `server.ip`, so refresh the live
        // connection record to the reachable IP for an immediate follow-up Pair action while
        // keeping `store_->remembered()` and `pins()` untouched until re-pairing succeeds.
        if (resp.reachable) { conn->updateServer(server); }
        onTerminalAuthFailure(conn, conn->id(), intent);
        return;
    case reducer::RestVerdict::VersionMismatch:
        onSessionVersionRefused(conn, server, intent, offered, resp);
        return;
    case reducer::RestVerdict::IdentityChanged:
        // The pin still guards the OLD cert, so no retry can succeed: it
        // takes a Forget to drop it. Falling through would park this on the
        // backoff curve as if the box were merely offline.
        {
            const QString id = conn->id();
            conn->markDisconnected();
            retryAttempts_.remove(id);
            lastFailure_.remove(id);
            if (intent != ConnectIntent::UserInitiated ||
                !finishCustomFailure(id, identityChangedMsg())) {
                emitErrorIfUserInitiated(intent, identityChangedMsg());
            }
        }
        return;
    case reducer::RestVerdict::Ok:
    case reducer::RestVerdict::ShuttingDown:
    case reducer::RestVerdict::Unreachable:
    case reducer::RestVerdict::ServerError:
        // Unreachable, 503 or malformed: park and back off.
        if (intent == ConnectIntent::UserInitiated) {
            const QString id = conn->id();
            conn->markDisconnected();
            const QString msg = unreachableMsgFor(resp.failure);
            if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
        } else {
            conn->markStale();
        }
        scheduleRetry(server, intent, resp.failure);
        return;
    }
}

void WifiConnectionManager::onSessionVersionRefused(WifiConnection* conn,
                                                    const models::DiscoveredServer& server,
                                                    ConnectIntent intent, int offered,
                                                    const models::SessionResponse& resp) {
    if (lowerOfferOrFail(conn, intent, offered, resp.supportedProtocol,
                         resp.supportedProtocolMin)) {
        conn->markStale();
        scheduleRetry(server, intent, resp.failure);
    }
}

bool WifiConnectionManager::lowerOfferOrFail(WifiConnection* conn, ConnectIntent intent,
                                             int offered, int supported, int supportedMin) {
    const auto negotiated = reducer::settleRejected(supported, supportedMin);
    const bool rangesOverlap = negotiated.verdict == reducer::ProtocolVerdict::RetryLower;
    // Strictly lower than what THIS request offered: a concurrent sibling (e.g. Path A + Path B
    // pairing) may already have lowered conn->offeredProtocolVersion() from a 409, and this reply
    // must still retry at the lowered version instead of terminating with versionMismatch.
    const bool offersSomethingNew = negotiated.settledVersion < offered;
    if (rangesOverlap && offersSomethingNew) {
        if (negotiated.settledVersion < conn->offeredProtocolVersion()) {
            conn->setOfferedProtocolVersion(negotiated.settledVersion);
        }
        return true;
    }
    // The row keeps saying which end must update after the attempt is torn down; an unreadable
    // 409 leaves the chip alone.
    const QString id = conn->id();
    conn->setProtocolCompat(reducer::compatForOutcome(negotiated));
    conn->markDisconnected();
    const QString msg = versionMsgFor(negotiated.verdict);
    if (intent != ConnectIntent::UserInitiated || !finishCustomFailure(id, msg)) {
        emitErrorIfUserInitiated(intent, msg);
    }
    return false;
}

bool WifiConnectionManager::asksForScreen(const WifiConnection& conn, int protocolVersion) const {
    if (!proto::settledSpeaksScreen(protocolVersion)) { return false; }
    const auto& caps = conn.lastCapabilities();
    if (caps.has_value() && caps->hasHostScreen) { return caps->hostScreen.supported; }
    // Before capabilities have been read on a reconnect, honor a remembered
    // screen grant unless the PC previously reported screen is not supported.
    const auto remembered = store_->facade().screenGrants().get(conn.id());
    return remembered.has_value() &&
           remembered->denyReason != std::optional<QString>(QStringLiteral("notSupported"));
}

void WifiConnectionManager::recordScreenGrant(const QString& id, const models::ScreenGrant& grant) {
    if (!grant.asked) { return; }
    store_->facade().screenGrants().put(
        id, models::RememberedScreenGrant{id, grant.granted, grant.denyReason});
}

void WifiConnectionManager::startSession(WifiConnection* conn,
                                         const models::DiscoveredServer& server,
                                         const std::shared_ptr<SatelliteClient>& client,
                                         const QString& connectionId,
                                         const models::SessionResponse& resp,
                                         const SessionMaterial& material, bool askedForScreen,
                                         bool enforceOldIpPin) {
    const QString id = conn->id();
    // Commit IP + cert-pin migration ONLY after TLS verification and session establishment
    // succeed. A stale unguarded pin at the new IP is replaced cleanly; a sibling's pin at
    // the old IP is preserved whenever another live or remembered satellite still uses it.
    const auto prevRow = rememberedRowFor(id);
    const std::optional<QString> prevIp =
        prevRow.has_value() ? std::optional<QString>(prevRow->ip) : std::nullopt;
    const bool addressMoved = prevIp.has_value() && !prevIp->isEmpty() && *prevIp != server.ip;
    if (addressMoved && enforceOldIpPin) {
        if (const auto oldPin = store_->facade().pins().pinnedFingerprint(*prevIp)) {
            if (!pinGuardsAPairingAt(server.ip, id)) {
                store_->facade().pins().pin(server.ip, *oldPin);
            }
        }
    }
    const bool keepOldPin = addressMoved && anyOtherConnectionUsesIp(*prevIp, id);
    conn->updateServer(server);
    // The SETTLED version, not the offered one: a pre-versioning
    // satellite echoes 1 whatever we asked for, and the 0x000C frame
    // shape follows the echo.
    const auto negotiated = reducer::settleAccepted(resp.protocolVersion);
    conn->setSettledProtocolVersion(negotiated.settledVersion, negotiated.satelliteBehind);
    conn->setProtocolCompat(reducer::compatForOutcome(negotiated));
    conn->setMaxControllers(resp.maxControllers);
    conn->setMouseControlGrant(resp.mouseControl.granted,
                               resp.mouseControl.reason.value_or(QString()));
    conn->applySessionEvent(reducer::session_event::Linked{});
    conn->applyPairingEvent(reducer::pair_event::SessionConfirmedLive{});
    const models::ScreenGrant screenGrant =
        models::ScreenGrant::fromAnswer(askedForScreen, resp.screen, resp.screenGrantPresent);
    client->setConnectionParams(material.token, material.sessionKey, negotiated.settledVersion);
    client->setScreenEpoch(screenGrant.granted, 0);
    store_->remember(server, keepOldPin);
    transientCustomConnections_.remove(id);
    retryAttempts_.remove(id);
    lastFailure_.remove(id);

    clearSessionRequests(id);
    conn->markConnected(
        client, connectionId, resp.epoch, resp.mouseControl.granted,
        /*onDead=*/
        [this, id, server] {
            disconnect(id);
            scheduleRetry(server, ConnectIntent::RetryAfterDeath);
        },
        /*onClose=*/
        [this, id, server](std::uint8_t reason) {
            if (auto* c = connections_.value(id, nullptr)) { handleServerClose(c, server, reason); }
        },
        /*onReconcile=*/
        [this, id, server] {
            if (auto* c = connections_.value(id, nullptr)) { reconcile(c, server); }
        },
        /*onRekey=*/
        [this, id, server] {
            if (auto* c = connections_.value(id, nullptr)) { rekey(c, server); }
        });
    conn->setScreenGrant(screenGrant);
    recordScreenGrant(id, screenGrant);
    conn->applyResults(resp.controllers);
    probeHostCapabilities(id, server);
    finishCustomSuccess(id, /*pairingStarted=*/false);
}

// The reply applied what was SENT, so a slot the user changed during the round trip is removed or
// re-sent on its own route.
void WifiConnectionManager::convergeLateSlots(WifiConnection* conn,
                                              const std::vector<reducer::DesiredSlot>& sent) {
    const QString id = conn->id();
    const auto converge =
        reducer::lateSlotConverge(sent, descriptorsToDesired(conn->desiredDescriptors()));
    for (std::uint8_t ctrlIdx : converge.removes) { deleteSlot(id, ctrlIdx); }
    for (std::uint8_t ctrlIdx : converge.resyncs) {
        const QString slotId = conn->slotIdForIndex(ctrlIdx);
        if (!slotId.isEmpty()) { syncSlot(id, slotId); }
    }
}

void WifiConnectionManager::reconcile(WifiConnection* conn,
                                      const models::DiscoveredServer& server) {
    const QString id = conn->id();
    if (conn->state() != SessionState::Live || reconcileInFlight_.contains(id)) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto client = conn->client();
    if (!client) { return; }
    const auto ack = client->latestHeartbeatAck();
    if (!ack.has_value()) { return; }
    if (!reducer::reconcileNeeded(static_cast<int>(ack->epoch), static_cast<int>(ack->activeBitmap),
                                  conn->lastAppliedEpoch(), conn->registeredBitmap())) {
        return;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const std::uint64_t generation = ++nextRequestGeneration_;
    reconcileInFlight_.insert(id, generation);
    http_->getSession(server.ip, server.httpPort, *connId, deviceId_, creds->proof,
                      [this, id, client, generation](const models::SessionViewDto& view) {
                          onReconcileReply(id, client, generation, view);
                      });
}

void WifiConnectionManager::onReconcileReply(const QString& id,
                                             const std::shared_ptr<SatelliteClient>& client,
                                             const std::uint64_t generation,
                                             const models::SessionViewDto& view) {
    if (reconcileInFlight_.value(id) != generation) { return; }
    reconcileInFlight_.remove(id);
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live || conn->client() != client) {
        return;
    }
    if (view.unauthorized()) {
        onTerminalAuthFailure(conn, id, ConnectIntent::RetryAfterDeath);
        return;
    }
    if (!view.reachable || view.httpStatus < 200 || view.httpStatus > 299) { return; }
    // The PC's "Allow screen and sound" toggle moves the session epoch and
    // reports the new grant in the reconcile read without requiring a new PUT.
    if (conn->adoptScreenGrantView(view.screen, view.screenGrantPresent)) {
        recordScreenGrant(id, conn->screenGrant());
    }
    if (view.connectionId == conn->connectionId() && conn->matchesAppliedView(view)) {
        conn->adoptEpoch(view.epoch);
        return;
    }
    // The converging PUT rotates the token and key, so retire the UDP tuple first.
    const auto server = conn->server();
    conn->markDisconnected();
    conn->markConnecting();
    openSession(conn, server, ConnectIntent::RetryAfterDeath);
}

namespace {

struct RenewalSlot {
    QString owner;
    reducer::DescriptorSlot descriptor;
    std::uint64_t revision;

    bool matches(const RenewalSlot& other) const {
        const bool sameOwner = owner == other.owner;
        const bool unchanged = revision == other.revision;
        return sameOwner && unchanged && descriptor.sameDescriptorAs(other.descriptor);
    }
};

using RenewalSlots = QMap<int, RenewalSlot>;

RenewalSlots renewalSlots(const WifiConnection& conn,
                          const QList<models::ControllerDescriptor>& descriptors,
                          const QHash<int, std::uint64_t>& revisions) {
    RenewalSlots snapshot;
    for (const auto& slot : descriptors) {
        const int index = slot.ctrlIdx;
        const reducer::DescriptorSlot descriptor{static_cast<std::uint8_t>(index), slot.type,
                                                 slot.caps, slot.touchpadMode};
        snapshot.insert(index, {conn.slotIdForIndex(index), descriptor, revisions.value(index)});
    }
    return snapshot;
}

struct RenewalPlan {
    QList<models::ControllerApplyDto> accepted;
    QList<int> removed;
    QList<QString> resync;
};

RenewalPlan planRenewal(const RenewalSlots& sent, const RenewalSlots& current,
                        const QList<models::ControllerApplyDto>& replies) {
    RenewalPlan plan;
    QSet<int> unchanged;
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
        const auto prior = sent.constFind(it.key());
        if (prior != sent.cend() && prior->matches(it.value())) {
            unchanged.insert(it.key());
        } else {
            plan.resync.append(it->owner);
        }
    }
    for (auto it = sent.cbegin(); it != sent.cend(); ++it) {
        if (!current.contains(it.key())) { plan.removed.append(it.key()); }
    }
    for (const auto& reply : replies) {
        if (unchanged.contains(reply.ctrlIdx)) { plan.accepted.append(reply); }
    }
    return plan;
}

} // namespace

struct WifiConnectionManager::RekeyRequest {
    QString id;
    std::shared_ptr<SatelliteClient> client;
    RenewalSlots sent;
    bool askedForScreen = false;
};

// A renewal keeps the socket and connection id, but the slot at any index can have changed.
void WifiConnectionManager::adoptRekey(WifiConnection* c, const RekeyRequest& request,
                                       const models::SessionResponse& resp,
                                       const SessionMaterial& material) {
    const auto negotiated = reducer::settleAccepted(resp.protocolVersion);
    c->setSettledProtocolVersion(negotiated.settledVersion, negotiated.satelliteBehind);
    c->setProtocolCompat(reducer::compatForOutcome(negotiated));
    const auto current =
        renewalSlots(*c, c->desiredDescriptors(), latestSlotRequests_.value(request.id));
    const auto plan = planRenewal(request.sent, current, resp.controllers);
    clearSessionRequests(request.id);
    const models::ScreenGrant screenGrant = models::ScreenGrant::fromAnswer(
        request.askedForScreen, resp.screen, resp.screenGrantPresent);
    request.client->setConnectionParams(material.token, material.sessionKey,
                                        negotiated.settledVersion);
    c->setScreenGrant(screenGrant);
    recordScreenGrant(request.id, screenGrant);
    c->adoptEpoch(resp.epoch);
    c->applyResults(plan.accepted);
    probeHostCapabilities(request.id, c->server());
    for (const int index : plan.removed) { deleteSlot(request.id, index); }
    for (const auto& owner : plan.resync) { syncSlot(request.id, owner); }
}

// A failed renewal leaves the existing session active until heartbeat death or terminal auth.
void WifiConnectionManager::onRekeyReply(const RekeyRequest& request,
                                         const std::array<std::uint8_t, 32>& pairingKey,
                                         const models::SessionResponse& resp, bool pinMismatch) {
    auto* const c = connections_.value(request.id, nullptr);
    if (c == nullptr || c->state() != SessionState::Live || c->client() != request.client) {
        return;
    }

    using reducer::RestVerdict;
    const RestVerdict verdict = reducer::classifyRest(restReplyOf(resp, pinMismatch));
    if (verdict == RestVerdict::Unauthorized) {
        onTerminalAuthFailure(c, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    if (verdict != RestVerdict::Ok) { return; }
    const auto material = sessionMaterialFrom(resp, pairingKey);
    if (!material.has_value()) { return; }
    // A renewal that repeats the active session key would reset the ChaCha20 send counter to 1
    // under an already-used key (nonce reuse), because the session token is AAD rather than part
    // of the nonce. Refuse it and keep the current monotonic counter intact.
    if (request.client->matchesActiveSessionKey(material->sessionKey)) {
        qWarning() << "WifiConnectionManager: refusing re-PUT renewal for" << request.id
                   << "that repeated the active session key";
        return;
    }
    adoptRekey(c, request, resp, *material);
}

void WifiConnectionManager::rekey(WifiConnection* conn, const models::DiscoveredServer& server) {
    if (conn->state() != SessionState::Live) { return; }
    const auto client = conn->client();
    if (!client) { return; }
    const QString id = conn->id();
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto descriptors = conn->desiredDescriptors();
    const auto sent = renewalSlots(*conn, descriptors, latestSlotRequests_.value(id));
    const bool askScreen = asksForScreen(*conn, conn->offeredProtocolVersion());
    const RekeyRequest request{id, client, sent, askScreen};
    http_->putSession(
        server.ip, server.httpPort, deviceId_, deviceName_, creds->proof, descriptors,
        conn->wantsMouseControl(), conn->offeredProtocolVersion(),
        [this, request, pairingKey = creds->pairingKey](const models::SessionResponse& resp,
                                                        bool pinMismatch) {
            onRekeyReply(request, pairingKey, resp, pinMismatch);
        },
        {}, askScreen);
}

void WifiConnectionManager::probeHostCapabilities(const QString& id,
                                                  const models::DiscoveredServer& server) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto client = conn->client();
    if (!client) { return; }
    const std::uint64_t gen = ++nextRequestGeneration_;
    pendingCapabilities_.insert(id, gen);
    http_->getCapabilities(server.ip, server.httpPort,
                           [this, id, client, gen](const models::CapabilitiesDto& caps) {
                               onHostCapabilities(id, client, gen, caps);
                           });
}

void WifiConnectionManager::onHostCapabilities(const QString& id,
                                               const std::shared_ptr<SatelliteClient>& client,
                                               const std::uint64_t generation,
                                               const models::CapabilitiesDto& caps) {
    auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    if (conn->client() != client || pendingCapabilities_.value(id) != generation) { return; }
    pendingCapabilities_.remove(id);
    if (!caps.reachable || caps.httpStatus < 200 || caps.httpStatus > 299) { return; }
    conn->setLastCapabilities(caps);
    const auto verdict = reducer::resolveHostControllerAudio(caps);
    conn->setHostControllerAudio(verdict.mic, verdict.speaker, verdict.hapticAudio);
    // A session opened before its PC's capabilities were read could not ask for
    // `screen`. Once capabilities report host.screen.supported, rekey ONCE to
    // ask; a session that already asked (granted or denied) is settled.
    if (!conn->screenGrant().asked && asksForScreen(*conn, conn->settledProtocolVersion())) {
        rekey(conn, conn->server());
    }
}

void WifiConnectionManager::handleServerClose(WifiConnection* conn,
                                              const models::DiscoveredServer& server,
                                              std::uint8_t reason) {
    const QString id = conn->id();
    const auto action = reducer::closeActionForReason(reason);
    const auto reasonName = reducer::closeReasonName(reason);
    conn->setLastCloseReason(
        QString::fromLatin1(reasonName.data(), static_cast<qsizetype>(reasonName.size())));
    conn->applySessionEvent(reducer::session_event::Closed{action});
    switch (action) {
    case reducer::CloseAction::DropKeyRePair:
        // unpaired: trust revoked. Store first so markStale's observers see Refused immediately.
        store_->refuseKey(id);
        conn->markStale();
        break;
    case reducer::CloseAction::StayDown:
        // replaced (newer PUT owns session) or kicked (admin disconnect on PC):
        // stay down without auto-reconnect and keep pairing keys intact (DESK-EDGE-07).
        conn->markDisconnected();
        if (reason == proto::kCloseReasonKicked) {
            const QString label = !server.name.isEmpty() ? server.name : server.ip;
            emit connectionEvent(
                makeError(util::localizedCopy(util::CopyKey::WifiKickedDisconnected, label)));
        }
        break;
    case reducer::CloseAction::RetryBackoff:
        // shutdown (transient).
        conn->markDisconnected();
        scheduleRetry(server, ConnectIntent::RetryAfterDeath);
        break;
    }
}

void WifiConnectionManager::scheduleRetry(const models::DiscoveredServer& server,
                                          ConnectIntent intent, reducer::TransportFailure failure) {
    if (intent == ConnectIntent::UserInitiated) { return; }
    const QString id = server.id();
    const int attempt = retryAttempts_.value(id, 0) + 1;
    retryAttempts_.insert(id, attempt);
    const auto delay = reducer::backoffDelayMs(attempt);
    if (auto* conn = connections_.value(id, nullptr)) {
        conn->setRetryDeadlineMs(QDateTime::currentMSecsSinceEpoch() + delay);
    }
    // A remembered satellite that is simply switched off retries forever, so the
    // cause is logged when it CHANGES and not on every tick. Without the guard a
    // machine left running overnight writes one line a minute for the same fact;
    // with it, an off satellite costs exactly one line, and a satellite that goes
    // from refused to unreachable — the tell for a box leaving the network — still
    // announces itself.
    const auto previous = lastFailure_.value(id, reducer::TransportFailure::None);
    if (failure != previous) {
        lastFailure_.insert(id, failure);
        qCInfo(lcNet, "satellite %s: %s; retrying in %llds", qUtf8Printable(id),
               failureName(failure), static_cast<long long>(delay / 1000));
    } else {
        qCDebug(lcNet, "satellite %s: still %s; retry %d in %llds", qUtf8Printable(id),
                failureName(failure), attempt, static_cast<long long>(delay / 1000));
    }
    const std::uint64_t generation = retryGeneration_.value(id, 0);
    QTimer::singleShot(static_cast<int>(delay), this,
                       [this, id, server, generation] { onRetryDue(id, server, generation); });
}

void WifiConnectionManager::onRetryDue(const QString& id, const models::DiscoveredServer& server,
                                       std::uint64_t generation) {
    // A disconnect since this retry was armed ended what it was retrying.
    const bool disconnectedSince = retryGeneration_.value(id, 0) != generation;
    if (disconnectedSince) { return; }
    auto* c = connections_.value(id, nullptr);
    if (c == nullptr) { return; }
    // Retry only from a settled state: a user-driven reconnect or forget in
    // the interim moved it out, and clobbering that would fight the user.
    if (c->state() != SessionState::Idle && c->state() != SessionState::Stale) { return; }
    // Idempotent, and on completion it persists any new IP and re-runs
    // autoReconnectAll, so a box that moved DHCP leases reconnects on its own
    // without the user opening Manage and pressing Scan.
    startDiscovery();
    // The direct attempt below still runs, so a satellite discovery cannot
    // reach (mDNS and broadcast blocked on the segment) is not left waiting on
    // a scan that may find nothing.
    models::DiscoveredServer target = server;
    for (const auto& r : store_->remembered()) {
        if (r.id == id) {
            target = r.toDiscovered();
            break;
        }
    }
    connectTo(target, ConnectIntent::RetryAfterDeath);
}

void WifiConnectionManager::onTerminalAuthFailure(WifiConnection* conn, const QString& id,
                                                  ConnectIntent intent) {
    // 401 NOT_PAIRED / BAD_PROOF. Terminal by contract, so the retry curve stops
    // here rather than hammering a revoked device. Store first so markStale's
    // observers see Refused immediately.
    store_->refuseKey(id);
    conn->markStale();
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
    if (intent != ConnectIntent::UserInitiated || !finishCustomFailure(id, rePairMsg())) {
        emitErrorIfUserInitiated(intent, rePairMsg());
    }
}

void WifiConnectionManager::emitErrorIfUserInitiated(ConnectIntent intent, const QString& message) {
    if (intent == ConnectIntent::UserInitiated) { emit connectionEvent(makeError(message)); }
}

void WifiConnectionManager::disconnect(const QString& id) {
    // First, and whether or not the connection is still here: every silent retry armed before this
    // point is now out of date. One armed after it, a death's own, still runs.
    const std::uint64_t nextGeneration = retryGeneration_.value(id, 0) + 1;
    retryGeneration_.insert(id, nextGeneration);
    reconnectLookupGen_.remove(id);
    auto* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return; }
    const auto server = conn->server();
    const auto cid = conn->connectionId();
    conn->markDisconnected();
    if (cid.has_value()) { releaseSession(id, server, *cid); }
}

void WifiConnectionManager::disconnectByUser(const QString& id) {
    heldByUser_.insert(id);
    disconnect(id);
}

void WifiConnectionManager::releaseSession(const QString& id,
                                           const models::DiscoveredServer& server,
                                           const QString& connectionId) {
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    // Best-effort only: the local side already treats the session as gone.
    http_->deleteSession(server.ip, server.httpPort, connectionId, deviceId_, creds->proof,
                         [](int, bool, const QString&) {});
}

void WifiConnectionManager::handBackLateGrant(const QString& id,
                                              const models::DiscoveredServer& server,
                                              const models::SessionResponse& resp) {
    if (resp.connectionId.has_value()) { releaseSession(id, server, *resp.connectionId); }
}

void WifiConnectionManager::forget(const QString& id) {
    // An approval request still aimed at this satellite would re-create it, keyed, when it lands.
    const bool anApprovalRequestAimsAtIt = reverseServer_.isValid() && reverseServer_.id() == id;
    if (anApprovalRequestAimsAtIt) { cancelReversePairing(); }
    auto* conn = connections_.value(id, nullptr);
    QString pinIp;
    // Self-unpair BEFORE dropping the key, since the proof needs it. Otherwise a
    // forgotten dish leaves a paired ghost row on the satellite.
    if (conn != nullptr) {
        const auto server = conn->server();
        pinIp = server.ip;
        const auto creds = credentialsFor(id);
        if (creds.has_value()) {
            http_->unpair(server.ip, server.httpPort, deviceId_, creds->proof,
                          [](int, bool, const QString&) {});
        }
        // The store drops a pin through the remembered row, and a satellite never remembered has
        // none: its pin, left by a handshake that never led to a key, would outlive the Forget.
        // Preserve the pin whenever a sibling satellite still uses the same IP.
        if (!server.ip.isEmpty() && !anyOtherSatelliteUsesIp(server.ip, id)) {
            store_->facade().pins().forget(server.ip);
        }
    } else if (const auto row = rememberedRowFor(id)) {
        pinIp = row->ip;
    }
    const bool preservePin = !pinIp.isEmpty() && anyOtherConnectionUsesIp(pinIp, id);
    disconnect(id);
    store_->forget(id, preservePin);
    transientCustomConnections_.remove(id);
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
    heldByUser_.remove(id);
    clearSessionRequests(id);
    if (auto* taken = connections_.take(id)) {
        taken->deleteLater();
        emit poolChanged();
    }
}

void WifiConnectionManager::prepareForSleep() {
    cancelCustomAddress();
    reconnectLookupGen_.clear();
    stopDiscovery();
    // Snapshot the keys: disconnect() fans out through poolChanged into the
    // hub's rebuild, which reshapes connections_ under a live iterator.
    const auto ids = connections_.keys();
    for (const auto& id : ids) { disconnect(id); }
}

void WifiConnectionManager::resumeFromSleep() {
    // A backoff curve armed before the suspend is measuring wall clock the
    // machine spent asleep, so the first attempt after a resume starts over.
    retryAttempts_.clear();
    lastFailure_.clear();
    autoReconnectAll();
}

void WifiConnectionManager::closeSessions() {
    // Every connection this manager parents, including one a forget left on deleteLater. Signals
    // are blocked as in the destructor: the owner calling this is on its way out.
    for (auto* c : findChildren<WifiConnection*>(Qt::FindDirectChildrenOnly)) {
        const QSignalBlocker block(c);
        c->markDisconnected();
    }
    reaper_->drain();
}

void WifiConnectionManager::autoReconnectAll() {
    for (const auto& r : store_->remembered()) {
        auto* existing = connections_.value(r.id, nullptr);
        if (existing == nullptr || existing->state() != SessionState::Live) {
            connectTo(r.toDiscovered(), ConnectIntent::AutoReconnect);
        }
    }
}

} // namespace dish::net
