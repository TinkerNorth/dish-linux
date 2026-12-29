// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "WifiConnectionManager.h"

#include "core/Bits.h"
#include "PairingOutcome.h"
#include "core/net/IpLiterals.h"
#include "core/net/Tofu.h"
#include "source/connection/DiscoveryGateway.h"
#include "source/connection/LANDiscovery.h"
#include "source/connection/MdnsDiscovery.h"
#include "source/http/SatelliteTlsVerifier.h"
#include "core/util/Hex.h"
#include "core/reducer/Backoff.h"
#include "core/reducer/CloseNotify.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "Models/CatalogAdapters.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/LateSlotConverge.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/ReversePairing.h"
#include "core/wire/SessionCrypto.h"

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
#include <random>
#include <type_traits>
#include <unordered_set>
#include <variant>

namespace dish::net {

namespace {

// QtInfoMsg floor: the per-tick "still <cause>" line is qCDebug and stays off
// unless someone asks for it with QT_LOGGING_RULES="dish.net.debug=true".
// Without the floor, Q_LOGGING_CATEGORY enables debug by default and a
// switched-off satellite is right back to one line per backoff tick.
Q_LOGGING_CATEGORY(lcNet, "dish.net", QtInfoMsg)

// Pins every user-facing string in this file to one .ts <context> entry.

ConnectionEvent makeError(const QString& msg) { return {ConnectionEventKind::Error, {}, msg}; }

ConnectionEvent pairingRequired(const models::DiscoveredServer& s) {
    return {ConnectionEventKind::PairingRequired, s, {}};
}

// Lives here rather than in core/reducer because it is the Qt-to-pure boundary.
std::vector<reducer::DesiredSlot>
descriptorsToDesired(const QList<models::ControllerDescriptor>& descriptors) {
    std::vector<reducer::DesiredSlot> out;
    out.reserve(static_cast<std::size_t>(descriptors.size()));
    for (const auto& d : descriptors) {
        out.push_back({static_cast<std::uint8_t>(d.ctrlIdx), d.type});
    }
    return out;
}

// What the verdict needs to know about one session PUT's reply, the connect's or the rekey's.
reducer::RestReply restReplyOf(const models::SessionResponse& resp, bool pinMismatch) {
    reducer::RestReply rr;
    rr.status = resp.httpStatus;
    rr.bodyParsed = resp.reachable;
    rr.code = resp.code.value_or(QString()).toStdString();
    rr.pinMismatch = pinMismatch;
    rr.failure = resp.failure;
    return rr;
}

QString unreachableMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "Server unreachable. Check it's powered on and on the same Wi-Fi.");
}
// One sentence per cause the user can act on. Everything else falls back to the
// generic line: a wrong-but-specific diagnosis is worse than an honest vague one.
const char* failureName(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::None:
        return "none";
    case reducer::TransportFailure::Unreachable:
        return "unreachable";
    case reducer::TransportFailure::Refused:
        return "connection refused";
    case reducer::TransportFailure::TimedOut:
        return "timed out";
    case reducer::TransportFailure::Tls:
        return "TLS failure";
    case reducer::TransportFailure::Aborted:
        return "aborted";
    case reducer::TransportFailure::Other:
        return "other";
    }
    return "other";
}

QString unreachableMsgFor(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::Refused:
        // The host is up and answering — it just has nothing on that port. Almost
        // always the satellite not being started, which the generic "check it's
        // powered on" line actively misdirects away from.
        return QCoreApplication::translate(
            "dish::net::WifiConnectionManager",
            "That machine is reachable, but no satellite is listening on it. Start "
            "Satellite there, then try again.");
    case reducer::TransportFailure::TimedOut:
        return QCoreApplication::translate(
            "dish::net::WifiConnectionManager",
            "The satellite stopped responding. It may have gone to sleep or left the "
            "network.");
    case reducer::TransportFailure::Tls:
        return QCoreApplication::translate(
            "dish::net::WifiConnectionManager",
            "Could not set up a secure connection to the satellite.");
    case reducer::TransportFailure::None:
    case reducer::TransportFailure::Unreachable:
    case reducer::TransportFailure::Aborted:
    case reducer::TransportFailure::Other:
        break;
    }
    return unreachableMsg();
}

QString linkFailedMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "The satellite accepted, but the controller link would not open. Try again.");
}

QString ipv6Msg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "This satellite's address is IPv6, and a satellite can only be reached over IPv4.");
}

QString rePairMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "This satellite no longer recognizes this device. Re-pair needed.");
}
QString versionMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "This app and the satellite speak different protocol versions.");
}
// The 409 body names the satellite's range, so the message can say which end is
// behind instead of leaving the user to guess. An unusable body falls back to
// the neutral wording above rather than blaming the wrong side.
QString versionMsgFor(reducer::ProtocolVerdict verdict) {
    switch (verdict) {
    case reducer::ProtocolVerdict::UpdateDish:
        return QCoreApplication::translate(
            "dish::net::WifiConnectionManager",
            "This satellite needs a newer version of Dish. Update the app and retry.");
    case reducer::ProtocolVerdict::UpdateSatellite:
        return QCoreApplication::translate(
            "dish::net::WifiConnectionManager",
            "This satellite is too old for this version of Dish. Update the satellite.");
    case reducer::ProtocolVerdict::Settled:
    case reducer::ProtocolVerdict::RetryLower:
    case reducer::ProtocolVerdict::Unusable:
        break;
    }
    return versionMsg();
}
QString identityChangedMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "This satellite's security identity changed. If it was reinstalled, forget it here and "
        "pair again.");
}
QString wrongPinMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "That PIN wasn't accepted. Check the code on the satellite and try again.");
}
QString pairPendingMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "The satellite hasn't confirmed pairing yet. Try again in a moment.");
}
QString reverseDeclinedMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "The satellite declined this device. Pairing was not approved.");
}
QString reverseTimedOutMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "Timed out waiting for approval on the satellite. Try again.");
}
QString reverseWindowClosedMsg() {
    return QCoreApplication::translate(
        "dish::net::WifiConnectionManager",
        "Open Pair a device on the PC first, or enter the PC's PIN.");
}
QString reverseRateLimitedMsg(int retryAfterSec) {
    if (retryAfterSec > 0) {
        return QCoreApplication::translate("dish::net::WifiConnectionManager",
                                           "Too many pairing requests. Wait %1 s, then try again.")
            .arg(retryAfterSec);
    }
    return QCoreApplication::translate("dish::net::WifiConnectionManager",
                                       "Too many pairing requests. Wait a moment, then try again.");
}

// The window an operator needs to read the PIN and approve on the satellite. The
// elapsed clock accumulates from these intervals rather than a wall-clock read,
// so the pure decision is driven by integers the manager fully controls.
constexpr int kReversePollIntervalMs = 1000;
constexpr std::int64_t kReverseDeadlineMs = 120'000;

std::vector<reducer::DiscoveredHostSignature>
satelliteSignatures(const QList<models::DiscoveredServer>& servers, const ConnectionStore& store) {
    std::vector<reducer::DiscoveredHostSignature> out;
    out.reserve(static_cast<std::size_t>(servers.size()));
    for (const auto& s : servers) {
        const bool paired = store.sharedKey(s.id()).has_value();
        out.push_back(reducer::DiscoveredHostSignature{
            s.id().toStdString(),
            s.name.toStdString(),
            s.ip.toStdString(),
            s.udpPort,
            true,
            paired,
            paired ? 2 : 0,
        });
    }
    return out;
}

} // namespace

WifiConnectionManager::WifiConnectionManager(ConnectionStore* store,
                                             const source::PriorityRequester* priority,
                                             QObject* parent)
    : QObject(parent), store_(store), http_(new HTTPClient(this)), priority_(priority) {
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
    discoveryWorkers_.push_back(DiscoveryWorker{
        done, std::thread([mailbox = discoveryMailbox_, cancel, done, gen] {
            QList<models::DiscoveredServer> mdns;
            std::thread mdnsThread([&mdns, cancel] {
                mdns = MdnsDiscovery::discover(MdnsDiscovery::kDefaultTimeoutMs, cancel.get());
            });
            const QList<models::DiscoveredServer> beacon = LANDiscovery::discover(
                LANDiscovery::kDefaultPort, LANDiscovery::kDefaultTimeoutMs, cancel.get());
            mdnsThread.join();
            const QList<models::DiscoveredServer> merged =
                DiscoveryGateway::mergeDiscovered(beacon, mdns);
            qInfo("discovery scan: broadcast=%lld mdns=%lld merged=%lld",
                  static_cast<long long>(beacon.size()), static_cast<long long>(mdns.size()),
                  static_cast<long long>(merged.size()));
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
        emitErrorIfUserInitiated(
            intent, tr("Refusing to connect to a non-local address (%1).").arg(server.ip));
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

void WifiConnectionManager::lookupHost(const QString& host, HostLookupCallback done) {
    if (hostLookupForTest_) {
        QPointer<WifiConnectionManager> self(this);
        hostLookupForTest_(host, [self, cb = std::move(done)](const QStringList& addrs,
                                                              const QString& err) mutable {
            if (!self) { return; }
            if (cb) { cb(addrs, err); }
        });
        return;
    }

    QHostInfo::lookupHost(host, this, [cb = std::move(done)](const QHostInfo& info) mutable {
        QStringList addrs;
        if (info.error() == QHostInfo::NoError) {
            for (const QHostAddress& a : info.addresses()) {
                if (a.protocol() == QAbstractSocket::IPv4Protocol ||
                    a.protocol() == QAbstractSocket::IPv6Protocol) {
                    addrs.append(a.toString());
                }
            }
        }
        if (cb) { cb(addrs, info.errorString()); }
    });
}

WifiConnectionManager::CustomTarget
WifiConnectionManager::customTargetFor(const QString& resolvedIp, const QString& hostname,
                                       const QString& customName, int httpPort, int udpPort) const {
    const QString trimmedHost = hostname.trimmed();
    const QString normalizedHost = trimmedHost.toLower();
    const QString trimmedName = customName.trimmed();

    auto matchesBasePorts = [&](const models::DiscoveredServer& candidate) {
        if (candidate.httpPort != httpPort) { return false; }
        return candidate.udpPort == udpPort || !candidate.machineId.isEmpty();
    };

    auto matchesExactHostname = [&](const models::DiscoveredServer& candidate) {
        return !normalizedHost.isEmpty() && matchesBasePorts(candidate) &&
               !candidate.hostname.isEmpty() &&
               candidate.hostname.compare(normalizedHost, Qt::CaseInsensitive) == 0;
    };

    auto matchesByIpFallback = [&](const models::DiscoveredServer& candidate) {
        if (!matchesBasePorts(candidate)) { return false; }
        if (!normalizedHost.isEmpty()) {
            if (!candidate.hostname.isEmpty() && candidate.machineId.isEmpty()) {
                // Two distinct non-empty hostnames without a shared machineId must never
                // merge by IP fallback (would mutate id() and orphan pairing keys).
                return false;
            }
            if (candidate.machineId.isEmpty() && candidate.hostname.isEmpty()) {
                // Never upgrade a legacy IP-only sibling into a hostname id that already
                // belongs to another connection or remembered satellite (e.g. different port).
                models::DiscoveredServer proposed = candidate;
                proposed.hostname = normalizedHost;
                const QString proposedId = proposed.id();
                if (connections_.contains(proposedId) || rememberedRowFor(proposedId).has_value() ||
                    store_->sharedKey(proposedId).has_value()) {
                    return false;
                }
            }
        }
        return candidate.ip == resolvedIp;
    };

    auto applyOverrides = [&](models::DiscoveredServer matched) {
        const QString beforeId = matched.id();
        const bool wasLegacyIpOnly = matched.machineId.isEmpty() && matched.hostname.isEmpty();
        matched.ip = resolvedIp;
        if (!normalizedHost.isEmpty()) { matched.hostname = normalizedHost; }
        if (!trimmedName.isEmpty()) {
            matched.name = trimmedName;
        } else if ((matched.name.isEmpty() || matched.name == resolvedIp) &&
                   !trimmedHost.isEmpty()) {
            matched.name = trimmedHost;
        }
        if (!matched.machineId.isEmpty()) { matched.udpPort = udpPort; }
        QString upgradedFrom;
        if (wasLegacyIpOnly && !normalizedHost.isEmpty() && matched.id() != beforeId) {
            upgradedFrom = beforeId;
        }
        return CustomTarget{std::move(matched), std::move(upgradedFrom)};
    };

    // Pass 1: when a hostname was supplied, match an existing record with that exact hostname
    // BEFORE falling back to IP matching (prevents map sort order from hijacking a colliding
    // legacy IP-only host at the same resolved IP).
    if (!normalizedHost.isEmpty()) {
        for (auto* conn : connections_) {
            if (matchesExactHostname(conn->server())) { return applyOverrides(conn->server()); }
        }
        for (const auto& r : store_->remembered()) {
            const models::DiscoveredServer candidate = r.toDiscovered();
            if (matchesExactHostname(candidate)) { return applyOverrides(candidate); }
        }
        for (const auto& s : discovered_) {
            if (matchesExactHostname(s)) { return applyOverrides(s); }
        }
    }

    // Pass 2: IP fallback only when no exact hostname match existed.
    for (auto* conn : connections_) {
        if (matchesByIpFallback(conn->server())) { return applyOverrides(conn->server()); }
    }
    for (const auto& r : store_->remembered()) {
        const models::DiscoveredServer candidate = r.toDiscovered();
        if (matchesByIpFallback(candidate)) { return applyOverrides(candidate); }
    }
    for (const auto& s : discovered_) {
        if (matchesByIpFallback(s)) { return applyOverrides(s); }
    }

    models::DiscoveredServer server;
    server.ip = resolvedIp;
    server.hostname = normalizedHost;
    if (!trimmedName.isEmpty()) {
        server.name = trimmedName;
    } else if (!trimmedHost.isEmpty()) {
        server.name = trimmedHost;
    } else {
        server.name = resolvedIp;
    }
    server.httpPort = httpPort;
    server.pairPort = httpPort;
    server.udpPort = udpPort;
    return CustomTarget{std::move(server), {}};
}

void WifiConnectionManager::dropTransientConnectionIfUnpaired(const QString& id) {
    if (!transientCustomConnections_.contains(id)) { return; }
    if (store_->sharedKey(id).has_value() || isRemembered(id)) {
        transientCustomConnections_.remove(id);
        return;
    }
    auto* conn = connections_.value(id, nullptr);
    if (conn == nullptr) {
        transientCustomConnections_.remove(id);
        return;
    }
    if (conn->state() == SessionState::Live || conn->boundSlotId().has_value()) { return; }

    const QString droppedIp = conn->server().ip;
    retireConnection(id);
    if (!droppedIp.isEmpty() && !anyOtherSatelliteUsesIp(droppedIp, id)) {
        store_->facade().pins().forget(droppedIp);
    }
}

void WifiConnectionManager::dropIdleTransientCustomConnections() {
    const QList<QString> ids = transientCustomConnections_.values();
    for (const QString& id : ids) {
        if (pairingInFlight_.contains(id)) { continue; }
        if (reversePhase_ != ReversePairingPhase::Idle && reverseServer_.isValid() &&
            reverseServer_.id() == id) {
            continue;
        }
        if (customAttempt_.has_value() && customAttempt_->connectionId == id) { continue; }
        dropTransientConnectionIfUnpaired(id);
    }
}

void WifiConnectionManager::startCustomSatelliteProbe(std::uint64_t generation,
                                                      const QString& resolvedIp,
                                                      const QString& hostname,
                                                      const QString& customName, int httpPort,
                                                      int udpPort, CustomConnectCallback done) {
    if (generation != customAttemptGen_) { return; }
    const CustomTarget target =
        customTargetFor(resolvedIp, hostname, customName, httpPort, udpPort);
    const models::DiscoveredServer& server = target.server;
    const QString targetId = WifiConnection::idFor(server);

    if (!target.upgradedFromLegacyIpId.isEmpty() && target.upgradedFromLegacyIpId != targetId &&
        !isRemembered(targetId) && !connections_.contains(targetId) &&
        !store_->sharedKey(targetId).has_value()) {
        // Migrate legacy IP-only row & pairing key at the exact same IP before dialing so
        // no pairing key is orphaned and no duplicate connection row survives.
        store_->upgradeLegacyIpRow(target.upgradedFromLegacyIpId, server);
        if (connections_.contains(target.upgradedFromLegacyIpId)) {
            disconnect(target.upgradedFromLegacyIpId);
            retireConnection(target.upgradedFromLegacyIpId);
        }
    }

    auto* existing = connections_.value(targetId, nullptr);
    if (existing != nullptr && existing->state() == SessionState::Live &&
        existing->server().ip == server.ip && existing->server().httpPort == server.httpPort &&
        existing->server().pairPort == server.pairPort &&
        existing->server().udpPort == server.udpPort) {
        if (existing->server().name != server.name ||
            existing->server().hostname != server.hostname) {
            existing->updateServer(server);
            if (isRemembered(targetId)) { store_->remember(server); }
        }
        if (done) { done({true, false, {}}); }
        return;
    }
    if (existing != nullptr &&
        (existing->state() == SessionState::Linking || existing->state() == SessionState::Live)) {
        disconnect(targetId);
    }
    const bool rememberedBefore = isRemembered(targetId);
    const bool existedBefore = connections_.contains(targetId) ||
                               store_->sharedKey(targetId).has_value() || rememberedBefore;
    if (!existedBefore) { transientCustomConnections_.insert(targetId); }
    customAttempt_ = CustomAttempt{generation, targetId, !existedBefore, std::move(done)};
    connectResolved(server, ConnectIntent::UserInitiated);
}

bool WifiConnectionManager::finishCustomSuccess(const QString& id, bool pairingStarted) {
    if (!customAttempt_.has_value() || customAttempt_->connectionId != id) { return false; }
    if (!pairingStarted) { transientCustomConnections_.remove(id); }
    auto cb = std::move(customAttempt_->done);
    customAttempt_.reset();
    if (cb) { cb({true, pairingStarted, {}}); }
    return true;
}

bool WifiConnectionManager::finishCustomFailure(const QString& id, const QString& errorMessage) {
    if (!customAttempt_.has_value() || customAttempt_->connectionId != id) { return false; }
    const bool dropTransient = customAttempt_->transientConnection;
    auto cb = std::move(customAttempt_->done);
    customAttempt_.reset();
    if (dropTransient) { dropTransientConnectionIfUnpaired(id); }
    if (cb) {
        cb({false, false, errorMessage});
        return true;
    }
    return false;
}

void WifiConnectionManager::cancelCustomAddress() {
    ++customAttemptGen_;
    if (!customAttempt_.has_value()) { return; }
    const QString id = customAttempt_->connectionId;
    const bool dropTransient = customAttempt_->transientConnection;
    customAttempt_.reset();
    if (dropTransient) { dropTransientConnectionIfUnpaired(id); }
}

void WifiConnectionManager::connectCustomAddress(const QString& host, int httpPort, int udpPort,
                                                 CustomConnectCallback done,
                                                 const QString& customName) {
    cancelCustomAddress();
    dropIdleTransientCustomConnections();
    const std::uint64_t gen = ++customAttemptGen_;
    const QString trimmed = host.trimmed();
    const QString trimmedName = customName.trimmed();
    const int effectiveHttpPort = httpPort > 0 ? httpPort : models::kDefaultHttpPort;
    const int effectiveUdpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;
    const std::string hostStd = trimmed.toStdString();

    auto failImmediate = [&](const QString& msg) {
        if (done) {
            done({false, false, msg});
        } else {
            emit connectionEvent(makeError(msg));
        }
    };

    if (isIpv6Address(hostStd)) {
        failImmediate(ipv6Msg());
        return;
    }
    if (isIpv4Literal(hostStd)) {
        if (!isPrivateHostLiteral(hostStd)) {
            failImmediate(tr("Refusing to connect to a non-local address (%1).").arg(trimmed));
            return;
        }
        startCustomSatelliteProbe(gen, trimmed, QString(), trimmedName, effectiveHttpPort,
                                  effectiveUdpPort, std::move(done));
        return;
    }

    auto onLookup = [this, gen, trimmed, trimmedName, effectiveHttpPort, effectiveUdpPort,
                     done = std::move(done)](const QStringList& addrs, const QString&) mutable {
        if (gen != customAttemptGen_) { return; }
        std::vector<std::string> stdAddrs;
        stdAddrs.reserve(static_cast<std::size_t>(addrs.size()));
        for (const QString& a : addrs) { stdAddrs.push_back(a.toStdString()); }
        const auto policy = selectResolvedSatelliteIpv4(stdAddrs);

        auto reportFailure = [&](const QString& msg) {
            if (done) {
                done({false, false, msg});
            } else {
                emit connectionEvent(makeError(msg));
            }
        };

        switch (policy.verdict) {
        case ResolvedAddressVerdict::AcceptedPrivateIpv4:
            startCustomSatelliteProbe(gen, QString::fromStdString(policy.resolvedIpv4), trimmed,
                                      trimmedName, effectiveHttpPort, effectiveUdpPort,
                                      std::move(done));
            return;
        case ResolvedAddressVerdict::RefusedNonLocalIpv4:
            reportFailure(tr("Refusing to connect to a non-local address (%1).").arg(trimmed));
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            reportFailure(
                QCoreApplication::translate("dish::net::WifiConnectionManager",
                                            "%1 resolved only to IPv6, and a satellite can only "
                                            "be reached over IPv4.")
                    .arg(trimmed));
            return;
        case ResolvedAddressVerdict::Unresolved:
            reportFailure(
                QCoreApplication::translate("dish::net::WifiConnectionManager",
                                            "Could not resolve %1. Check the hostname and "
                                            "your network.")
                    .arg(trimmed));
            return;
        }
    };

    lookupHost(trimmed, std::move(onLookup));
}

void WifiConnectionManager::cancelUpdateConnectionAddress() { ++editAddressGen_; }

void WifiConnectionManager::applyUpdatedConnectionAddress(std::uint64_t generation,
                                                          const QString& oldId,
                                                          const QString& resolvedIp,
                                                          const QString& hostname, int httpPort,
                                                          int udpPort, const QString& customName,
                                                          const EditAddressCallback& done) {
    if (generation != editAddressGen_) { return; }
    const auto oldRow = rememberedRowFor(oldId);
    if (!oldRow.has_value()) {
        if (done) { done({false, {}, tr("That connection is no longer saved.")}); }
        return;
    }

    // Capture the old session identity and credentials BEFORE store_->updateSatelliteAddress
    // moves or deletes `oldId`'s key (when newId != oldId), so DELETE /session still runs on
    // success without tearing anything down if validation fails.
    const auto oldCreds = credentialsFor(oldId);
    std::optional<models::DiscoveredServer> oldLiveServer;
    std::optional<QString> oldLiveCid;
    if (auto* oldConn = connections_.value(oldId, nullptr)) {
        if (const auto cid = oldConn->connectionId(); cid.has_value()) {
            oldLiveServer = oldConn->server();
            oldLiveCid = cid;
        }
    }

    const bool preserveOldPin = anyOtherSatelliteUsesIp(oldRow->ip, oldId);
    const auto res = store_->updateSatelliteAddress(oldId, resolvedIp, hostname, httpPort, udpPort,
                                                    customName, preserveOldPin);
    if (!res.ok) {
        QString err;
        if (res.errorToken == QLatin1String("conflict")) {
            err = tr("Another saved connection already uses that address.");
        } else if (res.errorToken == QLatin1String("pinConflict")) {
            err = tr("Another saved PC already uses a different security certificate at that "
                     "address.");
        } else {
            err = tr("That connection is no longer saved.");
        }
        if (done) { done({false, {}, err}); }
        return;
    }

    const auto updatedRow = rememberedRowFor(res.newId);
    const models::DiscoveredServer updatedServer =
        updatedRow.has_value() ? updatedRow->toDiscovered() : oldRow->toDiscovered();

    disconnect(oldId);
    if (res.newId != oldId && oldLiveCid.has_value() && oldLiveServer.has_value() &&
        oldCreds.has_value()) {
        // When newId != oldId, store_->updateSatelliteAddress already moved oldId's key to
        // res.newId, so disconnect(oldId)'s releaseSession could no longer read oldId's proof.
        http_->deleteSession(oldLiveServer->ip, oldLiveServer->httpPort, *oldLiveCid, deviceId_,
                             oldCreds->proof, [](int, bool, const QString&) {});
    }
    heldByUser_.remove(oldId);
    heldByUser_.remove(res.newId);
    retryAttempts_.remove(oldId);
    retryAttempts_.remove(res.newId);

    if (res.newId != oldId) {
        retireConnection(oldId);
        // Create the new WifiConnection BEFORE emitting connectionIdMigrated so
        // ConnectionHub::bind(slotId, res.newId) finds it and attaches migrated slots
        // prior to connectResolved opening PUT /session.
        ensureConnection(updatedServer);
        emit connectionIdMigrated(oldId, res.newId);
    } else if (auto* existing = connections_.value(oldId, nullptr)) {
        existing->clearCachedCapabilities();
        existing->updateServer(updatedServer);
    }

    emit poolChanged();
    connectResolved(updatedServer, ConnectIntent::UserInitiated);
    if (done) { done({true, res.newId, {}}); }
}

void WifiConnectionManager::updateConnectionAddress(const QString& oldId, const QString& host,
                                                    int httpPort, int udpPort, const QString& name,
                                                    EditAddressCallback done) {
    const std::uint64_t gen = ++editAddressGen_;
    const QString trimmed = host.trimmed();
    const QString trimmedName = name.trimmed();
    const int effectiveHttpPort = httpPort > 0 ? httpPort : models::kDefaultHttpPort;
    const int effectiveUdpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;
    const std::string hostStd = trimmed.toStdString();

    if (isIpv6Address(hostStd)) {
        if (done) { done({false, {}, ipv6Msg()}); }
        return;
    }
    if (isIpv4Literal(hostStd)) {
        if (!isPrivateHostLiteral(hostStd)) {
            if (done) {
                done({false,
                      {},
                      tr("Refusing to connect to a non-local address (%1).").arg(trimmed)});
            }
            return;
        }
        applyUpdatedConnectionAddress(gen, oldId, trimmed, QString(), effectiveHttpPort,
                                      effectiveUdpPort, trimmedName, done);
        return;
    }

    auto onLookup = [this, gen, oldId, trimmed, trimmedName, effectiveHttpPort, effectiveUdpPort,
                     done = std::move(done)](const QStringList& addrs, const QString&) {
        if (gen != editAddressGen_) { return; }
        std::vector<std::string> stdAddrs;
        stdAddrs.reserve(static_cast<std::size_t>(addrs.size()));
        for (const QString& a : addrs) { stdAddrs.push_back(a.toStdString()); }
        const auto policy = selectResolvedSatelliteIpv4(stdAddrs);

        switch (policy.verdict) {
        case ResolvedAddressVerdict::AcceptedPrivateIpv4:
            applyUpdatedConnectionAddress(gen, oldId, QString::fromStdString(policy.resolvedIpv4),
                                          trimmed, effectiveHttpPort, effectiveUdpPort, trimmedName,
                                          done);
            return;
        case ResolvedAddressVerdict::RefusedNonLocalIpv4:
            if (done) {
                done({false,
                      {},
                      tr("Refusing to connect to a non-local address (%1).").arg(trimmed)});
            }
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            if (done) {
                done({false,
                      {},
                      QCoreApplication::translate(
                          "dish::net::WifiConnectionManager",
                          "%1 resolved only to IPv6, and a satellite can only "
                          "be reached over IPv4.")
                          .arg(trimmed)});
            }
            return;
        case ResolvedAddressVerdict::Unresolved:
            if (done) {
                done({false,
                      {},
                      QCoreApplication::translate("dish::net::WifiConnectionManager",
                                                  "Could not resolve %1. Check the hostname and "
                                                  "your network.")
                          .arg(trimmed)});
            }
            return;
        }
    };

    lookupHost(trimmed, std::move(onLookup));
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
        pairAndConnect(conn, server, intent);
    }
}

void WifiConnectionManager::connectResolved(const models::DiscoveredServer& server,
                                            ConnectIntent intent) {
    if (refusesAddress(server, intent)) { return; }
    const QString id = WifiConnection::idFor(server);
    const bool isSilent = intent != ConnectIntent::UserInitiated;
    const bool userHeldItDown = heldByUser_.contains(id);
    if (isSilent && userHeldItDown) { return; }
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
    const bool isSilent = intent != ConnectIntent::UserInitiated;
    if (isSilent && heldByUser_.contains(id)) { return; }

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
                    intent, tr("Refusing to connect to a non-local address (%1).").arg(hostname));
            } else {
                c->markStale();
                scheduleRetry(server, intent, reducer::TransportFailure::Other);
            }
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            if (intent == ConnectIntent::UserInitiated) {
                c->markDisconnected();
                emitErrorIfUserInitiated(
                    intent, QCoreApplication::translate("dish::net::WifiConnectionManager",
                                                        "%1 resolved only to IPv6, and a satellite "
                                                        "can only be reached over IPv4.")
                                .arg(hostname));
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
                    intent, QCoreApplication::translate("dish::net::WifiConnectionManager",
                                                        "Could not resolve %1. Check the hostname "
                                                        "and your network.")
                                .arg(hostname));
            } else {
                c->markStale();
                scheduleRetry(server, intent, reducer::TransportFailure::Unreachable);
            }
            return;
        }
        }
    });
}

void WifiConnectionManager::pairWithPin(const models::DiscoveredServer& server,
                                        const QString& pin) {
    if (refusesAddress(server, ConnectIntent::UserInitiated)) {
        emit pairingFailed(WifiConnection::idFor(server), QStringLiteral("unreachable"));
        return;
    }
    auto* conn = ensureConnection(server);
    clearForUserAction(conn->id());
    if (conn->state() == SessionState::Live) { return; }
    conn->updateServer(server);
    conn->applyPairingEvent(reducer::pair_event::Submit{pin.toStdString()});
    conn->applySessionEvent(
        reducer::session_event::Connect{reducer::ConnectIntent::UserInitiated, true});
    conn->markConnecting();
    sendPinPair(conn, server, pin);
}

void WifiConnectionManager::sendPinPair(WifiConnection* conn,
                                        const models::DiscoveredServer& server,
                                        const QString& pin) {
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
        server.ip, server.pairPort, deviceId_, deviceName_, pin, QString(), offered,
        [this, id, sentOn, server, pin, offered](const models::PairResponse& response,
                                                 bool pinMismatch) {
            if (!pinMismatch && response.reachable &&
                (response.httpStatus == 429 || response.pinBurned)) {
                endPairingRequest(id, sentOn);
                if (auto* c = replyTarget(id, sentOn);
                    c != nullptr && c->state() == SessionState::Linking) {
                    c->markDisconnected();
                    const QString msg =
                        response.retryAfterSec > 0
                            ? tr("Too many pairing attempts. Generate a new code on the PC in %1 "
                                 "s.")
                                  .arg(response.retryAfterSec)
                            : tr("Too many pairing attempts. Generate a new code on the PC.");
                    emit connectionEvent(makeError(msg));
                    emit pairingFailed(id, QStringLiteral("pinBurned"));
                }
                return;
            }
            onPinPairReply(id, sentOn, server, pin, offered,
                           PairingOutcome::classify(response, pinMismatch));
        },
        std::move(peerCheck));
}

// Path A: the PIN the operator read off the satellite, typed into the sheet here.
void WifiConnectionManager::onPinPairReply(const QString& id,
                                           const QPointer<WifiConnection>& sentOn,
                                           const models::DiscoveredServer& server,
                                           const QString& pin, int offered,
                                           const PairingOutcome::Arm& outcome) {
    endPairingRequest(id, sentOn);
    // Forgotten while the POST was out, or forgotten and paired afresh: keeping the key would pair
    // a satellite the user removed, or key a newer attempt with an older answer.
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr) { return; }
    if (conn->state() != SessionState::Linking) { return; }
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                const bool wasPaired = store_->sharedKey(id).has_value();
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::Success});
                store_->setSharedKey(arm.sharedKeyHex, id);
                transientCustomConnections_.remove(id);
                if (reverseServer_.isValid() && reverseServer_.id() == id) {
                    clearReversePairingState();
                }
                openSession(conn, server, ConnectIntent::UserInitiated,
                            /*enforceOldIpPin=*/wasPaired);
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::IdentityChanged});
                conn->applySessionEvent(
                    reducer::session_event::PairClassified{reducer::PairVerdict::IdentityChanged});
                conn->markDisconnected();
                emit connectionEvent(makeError(identityChangedMsg()));
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                if (lowerOfferOrFail(conn, ConnectIntent::UserInitiated, offered, arm.supported,
                                     arm.supportedMin)) {
                    sendPinPair(conn, server, pin);
                } else {
                    conn->applyPairingEvent(reducer::pair_event::ReplyClassified{
                        reducer::PairVerdict::VersionMismatch});
                    emit pairingFailed(id, QStringLiteral("versionMismatch"));
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::AuthRequired>) {
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::AuthRequired});
                conn->markDisconnected();
                emit connectionEvent(makeError(wrongPinMsg()));
                emit pairingFailed(id, QStringLiteral("wrongPin"));
            } else if constexpr (std::is_same_v<T, PairingOutcome::PairingWindowClosed>) {
                conn->applyPairingEvent(reducer::pair_event::ReplyClassified{
                    reducer::PairVerdict::PairingWindowClosed});
                conn->markDisconnected();
                emit connectionEvent(makeError(reverseWindowClosedMsg()));
                emit pairingFailed(id, QStringLiteral("pairingWindowClosed"));
            } else if constexpr (std::is_same_v<T, PairingOutcome::RateLimited>) {
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::RateLimited});
                conn->markDisconnected();
                emit connectionEvent(makeError(reverseRateLimitedMsg(arm.retryAfterSec)));
                emit pairingFailed(id, QStringLiteral("pinBurned"));
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::Unreachable});
                conn->markDisconnected();
                emit connectionEvent(makeError(unreachableMsg()));
                emit pairingFailed(id, QStringLiteral("unreachable"));
            } else {
                conn->applyPairingEvent(
                    reducer::pair_event::ReplyClassified{reducer::PairVerdict::Pending});
                conn->markDisconnected();
                emit connectionEvent(makeError(pairPendingMsg()));
                emit pairingFailed(id, QStringLiteral("pending"));
            }
        },
        outcome);
}

WifiConnection* WifiConnectionManager::replyTarget(const QString& id,
                                                   const QPointer<WifiConnection>& sentOn) const {
    auto* current = connections_.value(id, nullptr);
    const bool isTheConnectionItWentOutOn = current != nullptr && current == sentOn.data();
    return isTheConnectionItWentOutOn ? current : nullptr;
}

void WifiConnectionManager::endPairingRequest(const QString& id,
                                              const QPointer<WifiConnection>& sentOn) {
    auto* current = connections_.value(id, nullptr);
    const bool aNewerConnectionOwnsTheFlag = current != nullptr && current != sentOn.data();
    if (aNewerConnectionOwnsTheFlag) { return; }
    pairingInFlight_.remove(id);
    emit pairingInFlightChanged();
}

// The value is random but the shape is fixed by the pure formatter, so the displayed PIN is always
// exactly 4 digits. Retrying avoids repeating the immediately preceding code.
QString WifiConnectionManager::drawReversePin(const QString& avoid) {
    std::random_device rd;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const QString candidate = QString::fromStdString(reducer::formatReversePin(rd()));
        if (avoid.isEmpty() || candidate != avoid) { return candidate; }
    }
    // Deterministic fallback guaranteeing a distinct 4-digit code if the RNG ever collided.
    const unsigned int next = (avoid.toUInt() + 1U) % 10000U;
    return QString::fromStdString(reducer::formatReversePin(next));
}

void WifiConnectionManager::armReverseAttempt(const models::DiscoveredServer& server,
                                              const QString& avoidPin) {
    reversePin_ = drawReversePin(avoidPin);
    reverseServer_ = server;
    const QString fallbackHost = server.ip.isEmpty() ? server.hostname : server.ip;
    reverseServerName_ = server.name.isEmpty() ? fallbackHost : server.name;
    reverseElapsedMs_ = 0;
    reverseDeadlineMs_ = kReverseDeadlineMs;
    reverseRetryAfterSec_ = 0;
    reverseSawPending_ = false;
    setReversePhase(ReversePairingPhase::AwaitingApproval);
}

bool WifiConnectionManager::hasPersistedPairing(const QString& id) const {
    return !id.isEmpty() && (store_->sharedKey(id).has_value() || isRemembered(id));
}

int WifiConnectionManager::reversePairingRemainingSec() const {
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval || reverseDeadlineMs_ <= 0) {
        return 0;
    }
    const std::int64_t remainingMs =
        std::max<std::int64_t>(0, reverseDeadlineMs_ - reverseElapsedMs_);
    return static_cast<int>((remainingMs + 999) / 1000);
}

// True while this reply still belongs to the attempt that is on screen. A cancel or a restart
// landing while the POST was in flight makes it a late reply for a superseded request, which must
// not start a poll loop of its own.
bool WifiConnectionManager::reverseAttemptIsCurrent(const models::DiscoveredServer& server,
                                                    const QString& pin) const {
    return reversePhase_ == ReversePairingPhase::AwaitingApproval && reverseServer_.isValid() &&
           reverseServer_.id() == server.id() && reversePin_ == pin;
}

// The expected arm: the operator has not answered yet, so the approval poll starts.
void WifiConnectionManager::startReversePoll() {
    if (reverseTimer_ == nullptr) {
        reverseTimer_ = new QTimer(this);
        reverseTimer_->setInterval(kReversePollIntervalMs);
        QObject::connect(reverseTimer_, &QTimer::timeout, this,
                         &WifiConnectionManager::pollReverseStatus);
    }
    reverseTimer_->start();
}

// The operator approved on the satellite, or it granted outright: key the connection and open it.
// Found or made by server rather than carried over, since a round trip lies behind either arm.
void WifiConnectionManager::adoptReverseGrant(const models::DiscoveredServer& server,
                                              const QString& sharedKeyHex) {
    const QString id = WifiConnection::idFor(server);
    const bool wasPaired = store_->sharedKey(id).has_value();
    auto* conn = ensureConnection(server);
    conn->markConnecting();
    store_->setSharedKey(sharedKeyHex, id);
    transientCustomConnections_.remove(id);
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    setReversePhase(ReversePairingPhase::Approved);
    openSession(conn, server, ConnectIntent::UserInitiated, /*enforceOldIpPin=*/wasPaired);
}

void WifiConnectionManager::applyReverseOutcome(const models::DiscoveredServer& server, int offered,
                                                const models::PairResponse& response,
                                                bool pinMismatch) {
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                // Approved synchronously, with no operator step.
                adoptReverseGrant(server, arm.sharedKeyHex);
            } else if constexpr (std::is_same_v<T, PairingOutcome::Pending>) {
                startReversePoll();
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                // Refused before the satellite reads the PIN, so the code on screen stays.
                auto* conn = ensureConnection(server);
                if (lowerOfferOrFail(conn, ConnectIntent::UserInitiated, offered, arm.supported,
                                     arm.supportedMin)) {
                    sendReversePair(conn, server, reversePin_);
                } else {
                    finishReverse(ReversePairingPhase::VersionMismatch);
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::PairingWindowClosed>) {
                emit connectionEvent(makeError(reverseWindowClosedMsg()));
                finishReverse(ReversePairingPhase::WindowClosed);
            } else if constexpr (std::is_same_v<T, PairingOutcome::RateLimited>) {
                reverseRetryAfterSec_ = std::max(0, arm.retryAfterSec);
                emit connectionEvent(makeError(reverseRateLimitedMsg(reverseRetryAfterSec_)));
                finishReverse(ReversePairingPhase::RateLimited);
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                emit connectionEvent(makeError(identityChangedMsg()));
                finishReverse(ReversePairingPhase::IdentityChanged);
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                // The transport's own words ("connect failed") are not a sentence for a user.
                emit connectionEvent(makeError(unreachableMsg()));
                finishReverse(ReversePairingPhase::TimedOut);
            } else {
                // AuthRequired: reachable, but no pending grant was staged.
                emit connectionEvent(makeError(response.error.value_or(unreachableMsg())));
                finishReverse(ReversePairingPhase::TimedOut);
            }
        },
        PairingOutcome::classify(response, pinMismatch));
}

void WifiConnectionManager::onReversePairReply(const QString& id,
                                               const QPointer<WifiConnection>& sentOn,
                                               const models::DiscoveredServer& server,
                                               const QString& pin, int offered,
                                               const models::PairResponse& response,
                                               bool pinMismatch) {
    endPairingRequest(id, sentOn);
    if (!reverseAttemptIsCurrent(server, pin)) { return; }
    applyReverseOutcome(server, offered, response, pinMismatch);
}

void WifiConnectionManager::requestReversePairing(const models::DiscoveredServer& server) {
    // A fresh request supersedes any in-flight one and clears a previous attempt's terminal arm.
    // Keep a transient custom connection alive when retrying "New code" for the same server;
    // drop a previous DIFFERENT transient server if one was superseded.
    const QString prevId = reverseServer_.isValid() ? reverseServer_.id() : QString();
    const QString prevPin = (prevId == server.id()) ? reversePin_ : QString();
    clearReversePairingState();
    if (!prevId.isEmpty() && prevId != server.id()) { dropTransientConnectionIfUnpaired(prevId); }
    if (refusesAddress(server, ConnectIntent::UserInitiated)) { return; }

    auto* conn = ensureConnection(server);
    clearForUserAction(conn->id());
    conn->updateServer(server);
    armReverseAttempt(server, prevPin);
    sendReversePair(conn, server, reversePin_);
}

void WifiConnectionManager::sendReversePair(WifiConnection* conn,
                                            const models::DiscoveredServer& server,
                                            const QString& pin) {
    // The happy-path reply is {ok:false, pending:true}, which then gets polled.
    const QString id = conn->id();
    const auto sentOn = QPointer<WifiConnection>(conn);
    pairingInFlight_.insert(id);
    emit pairingInFlightChanged();
    const int offered = conn->offeredProtocolVersion();
    // Guard the TLS encrypted edge so an attempt cancelled before the handshake
    // completes cannot write an unguarded pin entry into the pin store.
    HTTPClient::PinVerifier peerCheck = [this, server, pin](const QString& host,
                                                            const QByteArray& certDer,
                                                            bool& pinMismatch) -> bool {
        if (!reverseAttemptIsCurrent(server, pin)) { return false; }
        auto base = http::pinVerifierOver(
            store_->facade().pins(), [this](const QString& h) { return pinGuardsAPairingAt(h); });
        return base(host, certDer, pinMismatch);
    };
    // Empty operator pin, displayed pin as clientPin: that is what selects Path B server-side.
    http_->pair(
        server.ip, server.pairPort, deviceId_, deviceName_, QString(), pin, offered,
        [this, id, sentOn, server, pin, offered](const models::PairResponse& response,
                                                 bool pinMismatch) {
            onReversePairReply(id, sentOn, server, pin, offered, response, pinMismatch);
        },
        std::move(peerCheck));
}

// What the reducer needs to know about one /pairstatus answer.
reducer::ApprovalReply WifiConnectionManager::approvalReplyOf(const models::PairResponse& status) {
    reducer::ApprovalReply ar;
    ar.status = status.httpStatus;
    ar.bodyParsed = status.reachable;
    ar.statusStr = status.status.value_or(QString()).toStdString();
    ar.hasSharedKey = status.sharedKey.has_value() && !status.sharedKey->isEmpty();
    ar.error = status.error.value_or(QString()).toStdString();
    ar.pinBurned = status.pinBurned;
    return ar;
}

// `sharedKeyHex` is what the Approve arm adopts; the reducer only says Approve when the reply
// carried one, and value_or at the call site keeps that invariant local rather than asking a reader
// to carry it across two files.
void WifiConnectionManager::applyReverseAction(reducer::ReversePairingAction action,
                                               const QString& sharedKeyHex, int retryAfterSec,
                                               const models::DiscoveredServer& server) {
    switch (action) {
    case reducer::ReversePairingAction::Approve:
        adoptReverseGrant(server, sharedKeyHex);
        break;
    case reducer::ReversePairingAction::Decline:
        emit connectionEvent(makeError(reverseDeclinedMsg()));
        finishReverse(ReversePairingPhase::Declined);
        break;
    case reducer::ReversePairingAction::WindowClosed:
        emit connectionEvent(makeError(reverseWindowClosedMsg()));
        finishReverse(ReversePairingPhase::WindowClosed);
        break;
    case reducer::ReversePairingAction::RateLimited:
        reverseRetryAfterSec_ = std::max(0, retryAfterSec);
        emit connectionEvent(makeError(reverseRateLimitedMsg(reverseRetryAfterSec_)));
        finishReverse(ReversePairingPhase::RateLimited);
        break;
    case reducer::ReversePairingAction::TimeOut:
        emit connectionEvent(makeError(reverseTimedOutMsg()));
        finishReverse(ReversePairingPhase::TimedOut);
        break;
    case reducer::ReversePairingAction::KeepPolling:
        break; // the timer re-fires on its own
    }
}

// The poll slot is free again the moment a reply lands, whether or not the reply is still wanted:
// a superseded GET that left the flag set would stall every later poll of the next attempt.
void WifiConnectionManager::onReverseStatusReply(const models::PairResponse& status,
                                                 bool pinMismatch,
                                                 const models::DiscoveredServer& server) {
    reversePollInFlight_ = false;
    // A cancel or restart raced this GET, so its reply is superseded.
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval || !reverseServer_.isValid() ||
        reverseServer_.id() != server.id()) {
        return;
    }
    // Terminal, and ahead of the approval ladder: polling on would just spend the operator's whole
    // window against a box we can no longer authenticate.
    if (pinMismatch) {
        emit connectionEvent(makeError(identityChangedMsg()));
        finishReverse(ReversePairingPhase::IdentityChanged);
        return;
    }
    const auto reply = approvalReplyOf(status);
    const auto approval = reducer::classifyApproval(reply, reverseSawPending_);
    // Latched AFTER classifying, so the first pending answer is classified as the first one.
    if (reply.statusStr == "pending") { reverseSawPending_ = true; }
    applyReverseAction(
        reducer::nextReversePairingAction(approval, reverseElapsedMs_, reverseDeadlineMs_),
        status.sharedKey.value_or(QString()), status.retryAfterSec, server);
}

void WifiConnectionManager::pollReverseStatus() {
    if (reversePhase_ != ReversePairingPhase::AwaitingApproval || !reverseServer_.isValid()) {
        return;
    }
    reverseElapsedMs_ += kReversePollIntervalMs;
    emit reversePairingChanged();
    // A slow GET must not stack behind the 1 s timer.
    if (reversePollInFlight_) { return; }
    reversePollInFlight_ = true;

    const models::DiscoveredServer server = reverseServer_;
    const QString pin = reversePin_;
    HTTPClient::PinVerifier peerCheck = [this, server, pin](const QString& host,
                                                            const QByteArray& certDer,
                                                            bool& pinMismatch) -> bool {
        if (!reverseAttemptIsCurrent(server, pin)) { return false; }
        auto base = http::pinVerifierOver(
            store_->facade().pins(), [this](const QString& h) { return pinGuardsAPairingAt(h); });
        return base(host, certDer, pinMismatch);
    };
    http_->pairStatus(
        server.ip, server.pairPort, deviceId_,
        [this, server](const models::PairResponse& status, bool pinMismatch) {
            onReverseStatusReply(status, pinMismatch, server);
        },
        std::move(peerCheck));
}

void WifiConnectionManager::clearReversePairingState() {
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    reversePollInFlight_ = false;
    if (reversePhase_ != ReversePairingPhase::Idle) {
        reversePin_.clear();
        reverseServerName_.clear();
        reverseServer_ = {};
        reverseElapsedMs_ = 0;
        reverseRetryAfterSec_ = 0;
        setReversePhase(ReversePairingPhase::Idle);
    }
}

void WifiConnectionManager::cancelReversePairing() {
    const QString prevId = reverseServer_.isValid() ? reverseServer_.id() : QString();
    clearReversePairingState();
    if (!prevId.isEmpty()) { dropTransientConnectionIfUnpaired(prevId); }
}

void WifiConnectionManager::abandonPairing(const QString& id) {
    if (id.isEmpty()) { return; }
    if (reverseServer_.isValid() && reverseServer_.id() == id) { clearReversePairingState(); }
    if (hasPersistedPairing(id)) { return; }
    transientCustomConnections_.remove(id);
    auto* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return; }
    if (conn->state() == SessionState::Live || conn->boundSlotId().has_value()) { return; }
    const QString droppedIp = conn->server().ip;
    retireConnection(id);
    if (!droppedIp.isEmpty() && !anyOtherSatelliteUsesIp(droppedIp, id)) {
        store_->facade().pins().forget(droppedIp);
    }
}

void WifiConnectionManager::finishReverse(ReversePairingPhase terminal) {
    if (reverseTimer_ != nullptr) { reverseTimer_->stop(); }
    reversePollInFlight_ = false;
    // The pin and server name survive the terminal arm so the sheet can still
    // name what it was pairing; the next request or cancel clears them.
    setReversePhase(terminal);
}

void WifiConnectionManager::setReversePhase(ReversePairingPhase phase) {
    reversePhase_ = phase;
    emit reversePairingChanged();
}

void WifiConnectionManager::pairAndConnect(WifiConnection* conn,
                                           const models::DiscoveredServer& server,
                                           ConnectIntent intent) {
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
        [this, id, sentOn, server, intent, offered](const models::PairResponse& response,
                                                    bool pinMismatch) {
            onConnectPairReply(id, sentOn, server, intent, offered,
                               PairingOutcome::classify(response, pinMismatch));
        },
        std::move(peerCheck));
}

// The pair a connect starts with when no key is on file, sent without a PIN.
void WifiConnectionManager::onConnectPairReply(const QString& id,
                                               const QPointer<WifiConnection>& sentOn,
                                               const models::DiscoveredServer& server,
                                               ConnectIntent intent, int offered,
                                               const PairingOutcome::Arm& outcome) {
    endPairingRequest(id, sentOn);
    auto* conn = replyTarget(id, sentOn);
    if (conn == nullptr || conn->state() != SessionState::Linking) { return; }
    std::visit(
        [&](auto&& arm) {
            using T = std::decay_t<decltype(arm)>;
            if constexpr (std::is_same_v<T, PairingOutcome::Success>) {
                const bool wasPaired = store_->sharedKey(id).has_value();
                store_->setSharedKey(arm.sharedKeyHex, id);
                transientCustomConnections_.remove(id);
                openSession(conn, server, intent, /*enforceOldIpPin=*/wasPaired);
            } else if constexpr (std::is_same_v<T, PairingOutcome::AuthRequired> ||
                                 std::is_same_v<T, PairingOutcome::Pending> ||
                                 std::is_same_v<T, PairingOutcome::PairingWindowClosed>) {
                // First-time pair, or the server forgot us. Silent intents
                // park in Stale so the next user tap gets the dialog.
                if (intent == ConnectIntent::UserInitiated) {
                    conn->updateServer(server);
                    conn->markDisconnected();
                    finishCustomSuccess(id, /*pairingStarted=*/true);
                    emit connectionEvent(pairingRequired(server));
                } else {
                    conn->markStale();
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::RateLimited>) {
                if (intent == ConnectIntent::UserInitiated) {
                    conn->markDisconnected();
                    const QString msg = reverseRateLimitedMsg(arm.retryAfterSec);
                    if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
                } else {
                    conn->markStale();
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::VersionMismatch>) {
                if (lowerOfferOrFail(conn, intent, offered, arm.supported, arm.supportedMin)) {
                    pairAndConnect(conn, server, intent);
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::IdentityChanged>) {
                conn->markDisconnected();
                if (intent != ConnectIntent::UserInitiated ||
                    !finishCustomFailure(id, identityChangedMsg())) {
                    emitErrorIfUserInitiated(intent, identityChangedMsg());
                }
            } else if constexpr (std::is_same_v<T, PairingOutcome::Unreachable>) {
                if (intent == ConnectIntent::UserInitiated) {
                    conn->markDisconnected();
                    const QString msg = unreachableMsgFor(arm.failure);
                    if (!finishCustomFailure(id, msg)) { emit connectionEvent(makeError(msg)); }
                } else {
                    conn->markStale();
                }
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
        onTerminalAuthFailure(conn, id, intent);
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

bool WifiConnectionManager::fetchScreen(const QString& id, const QString& acceptLanguage,
                                        HTTPClient::ScreenCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->getScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                     [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
                         if (resp.unauthorized()) {
                             auto* const current = connections_.value(id, nullptr);
                             if (current != nullptr && current->client() == client) {
                                 onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                             }
                         }
                         if (cb) { cb(resp); }
                     });
    return true;
}

bool WifiConnectionManager::writeScreen(const QString& id,
                                        const models::ScreenWriteRequest& request,
                                        const QString& acceptLanguage, HTTPClient::ScreenCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    if (request.isEmpty()) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->postScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage, request,
                      [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
                          if (resp.unauthorized()) {
                              auto* const current = connections_.value(id, nullptr);
                              if (current != nullptr && current->client() == client) {
                                  onTerminalAuthFailure(current, id,
                                                        ConnectIntent::RetryAfterDeath);
                              }
                          }
                          if (cb) { cb(resp); }
                      });
    return true;
}

bool WifiConnectionManager::closeScreenApp(const QString& id, const QString& appId,
                                           const QString& acceptLanguage, HTTPClient::ScreenCb cb,
                                           bool force) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted() || appId.isEmpty()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->deleteScreenApp(
        server.ip, server.httpPort, appId, deviceId_, creds->proof, acceptLanguage,
        [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
            if (resp.unauthorized()) {
                auto* const current = connections_.value(id, nullptr);
                if (current != nullptr && current->client() == client) {
                    onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                }
            }
            if (cb) { cb(resp); }
        },
        force);
    return true;
}

bool WifiConnectionManager::fetchScreenTargets(const QString& id, HTTPClient::ScreenTargetsCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->getScreenTargets(
        server.ip, server.httpPort, deviceId_, creds->proof,
        [this, id, client, cb = std::move(cb)](const models::CastTargetsResponse& resp) {
            if (resp.unauthorized()) {
                auto* const current = connections_.value(id, nullptr);
                if (current != nullptr && current->client() == client) {
                    onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                }
            }
            if (cb) { cb(resp); }
        });
    return true;
}

void WifiConnectionManager::updateClientScreenEpoch(const QString& id, std::uint32_t screenEpoch) {
    if (auto* conn = connections_.value(id, nullptr)) { conn->setClientScreenEpoch(screenEpoch); }
}

bool WifiConnectionManager::fetchScreenLibrary(const QString& id, const QString& acceptLanguage,
                                               const QString& etag,
                                               HTTPClient::ScreenLibraryCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenLibrary(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                            etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArt(const QString& id, const QString& appId,
                                              const QString& variant, const QString& etag,
                                              HTTPClient::ArtCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArt(server.ip, server.httpPort, appId, variant, deviceId_, creds->proof,
                           etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArtWithMeta(const QString& id, const QString& appId,
                                                      const QString& variant, const QString& etag,
                                                      HTTPClient::ArtMetaCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArtWithMeta(server.ip, server.httpPort, appId, variant, deviceId_,
                                   creds->proof, etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenDisplays(const QString& id,
                                                HTTPClient::ScreenDisplaysCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenDisplays(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenStreams(const QString& id,
                                               HTTPClient::MultiStreamListCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenStreams(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::createScreenStream(const QString& id,
                                               const models::MultiStreamCreateRequest& request,
                                               const QString& acceptLanguage,
                                               HTTPClient::MultiStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->createScreenStream(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                              request, std::move(cb));
    return true;
}

bool WifiConnectionManager::patchScreenStream(const QString& id, const QString& streamId,
                                              const models::MultiStreamPatchRequest& request,
                                              const QString& acceptLanguage,
                                              HTTPClient::MultiStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->patchScreenStream(server.ip, server.httpPort, streamId, deviceId_, creds->proof,
                             acceptLanguage, request, std::move(cb));
    return true;
}

bool WifiConnectionManager::deleteScreenStream(const QString& id, const QString& streamId,
                                               bool stopApp, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->deleteScreenStream(server.ip, server.httpPort, streamId, deviceId_, creds->proof,
                              stopApp, std::move(cb));
    return true;
}

bool WifiConnectionManager::setStreamInputPolicy(const QString& id, const QString& streamId,
                                                 const QString& targetDeviceId,
                                                 const QString& policy, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setStreamInputPolicy(server.ip, server.httpPort, streamId, targetDeviceId, policy,
                                deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::setRosterPanicMute(const QString& id, bool muted,
                                               HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setRosterPanicMute(server.ip, server.httpPort, muted, deviceId_, creds->proof,
                              std::move(cb));
    return true;
}

bool WifiConnectionManager::setCastOverlay(const QString& id,
                                           const models::CastOverlayRequest& request,
                                           HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setCastOverlay(server.ip, server.httpPort, request, deviceId_, creds->proof,
                          std::move(cb));
    return true;
}

bool WifiConnectionManager::putHostToSleep(const QString& id, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postHostSleep(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

QString WifiConnectionManager::macAddressFor(const QString& id) const {
    if (const auto* conn = connections_.value(id, nullptr)) {
        if (!conn->server().macAddress.isEmpty()) { return conn->server().macAddress; }
        if (const auto& caps = conn->lastCapabilities();
            caps.has_value() && !caps->macAddress.isEmpty()) {
            return caps->macAddress;
        }
    }
    for (const auto& r : store_->remembered()) {
        if (r.id == id && !r.macAddress.isEmpty()) { return r.macAddress; }
    }
    for (const auto& d : discovered_) {
        if (d.id() == id && !d.macAddress.isEmpty()) { return d.macAddress; }
    }
    return {};
}

void WifiConnectionManager::rememberMacAddress(const QString& id, const QString& macAddress) {
    const QString trimmed = macAddress.trimmed();
    if (id.isEmpty() || trimmed.isEmpty()) { return; }
    if (auto* conn = connections_.value(id, nullptr)) {
        auto srv = conn->server();
        if (srv.macAddress != trimmed) {
            srv.macAddress = trimmed;
            conn->updateServer(srv);
            if (isRemembered(id)) { store_->remember(srv); }
        }
    } else if (auto srv = resolveKnownServer(id); srv.has_value() && srv->macAddress != trimmed) {
        srv->macAddress = trimmed;
        if (isRemembered(id)) { store_->remember(*srv); }
    }
}

std::optional<std::array<std::uint8_t, 32>>
WifiConnectionManager::sessionPairingKey(const QString& id) const {
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return std::nullopt; }
    return creds->pairingKey;
}

std::optional<models::RememberedScreenGrant>
WifiConnectionManager::rememberedScreenGrant(const QString& id) const {
    return store_->facade().screenGrants().get(id);
}

bool WifiConnectionManager::fetchConnectionDiagnostics(const QString& id, int timeoutMs,
                                                       HTTPClient::RawCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return false; }
    const bool live =
        conn->state() == SessionState::Live || conn->state() == SessionState::Faltering;
    const auto connId = conn->connectionId();
    if (!live || !connId.has_value()) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getConnectionDiagnostics(server.ip, server.httpPort, *connId, deviceId_, creds->proof,
                                    timeoutMs, std::move(cb));
    return true;
}

void WifiConnectionManager::clearSessionRequests(const QString& id) {
    reconcileInFlight_.remove(id);
    pendingCapabilities_.remove(id);
    latestSlotRequests_.remove(id);
}

WifiConnectionManager::SlotRequest
WifiConnectionManager::beginSlotRequest(const WifiConnection& conn, const QString& connectionId,
                                        const QString& slotId, const int index) {
    const std::uint64_t generation = ++nextRequestGeneration_;
    latestSlotRequests_[conn.id()].insert(index, generation);
    return {conn.id(), connectionId, slotId, index, generation, conn.client()};
}

WifiConnection* WifiConnectionManager::currentSlotTarget(const SlotRequest& request) const {
    const auto latest = latestSlotRequests_.value(request.id).value(request.index);
    if (latest != request.generation) { return nullptr; }
    auto* const conn = connections_.value(request.id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return nullptr; }
    if (conn->client() != request.client || conn->connectionId() != request.connectionId) {
        return nullptr;
    }
    if (conn->slotIdForIndex(request.index) != request.slotId) { return nullptr; }
    return conn;
}

void WifiConnectionManager::syncSlot(const QString& id, const QString& slotId) {
    const auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto descriptor = conn->descriptorFor(slotId);
    if (!descriptor.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto request = beginSlotRequest(*conn, *connId, slotId, descriptor->ctrlIdx);
    const models::DiscoveredServer server = conn->server();
    http_->putController(server.ip, server.httpPort, *connId, deviceId_, creds->proof, *descriptor,
                         [this, request](const models::ControllerPutResponse& resp) {
                             onSlotSynced(request, resp);
                         });
}

namespace {

const models::ControllerApplyDto* slotReplyFor(const models::ControllerPutResponse& resp,
                                               const int index) {
    if (!resp.reachable || resp.httpStatus < 200 || resp.httpStatus > 299) { return nullptr; }
    if (resp.error.has_value() || !resp.controller.has_value()) { return nullptr; }
    if (resp.controller->ctrlIdx != index || resp.controller->result.isEmpty()) { return nullptr; }
    return &*resp.controller;
}

models::ControllerApplyDto unreadableSlotResult(const int index) {
    models::ControllerApplyDto failed;
    failed.ctrlIdx = index;
    failed.resultCode = proto::kApplyUnknown;
    const auto name = proto::applyResultName(failed.resultCode);
    failed.result = QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
    return failed;
}

} // namespace

void WifiConnectionManager::onSlotSynced(const SlotRequest& request,
                                         const models::ControllerPutResponse& resp) {
    auto* const conn = currentSlotTarget(request);
    if (conn == nullptr) { return; }
    if (resp.unauthorized()) {
        onTerminalAuthFailure(conn, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    const auto* const result = slotReplyFor(resp, request.index);
    if (result == nullptr) {
        conn->applyResults({unreadableSlotResult(request.index)});
        return;
    }
    const bool wasUnavailable = conn->capabilitiesBackendAvailable() == std::optional<bool>(false);
    const bool preApplyProbe = pendingCapabilities_.contains(request.id);
    const bool failed = result->resultCode == proto::kApplyBackendUnavailable;
    const bool refresh = result->slotIsLive() && (wasUnavailable || preApplyProbe);
    conn->adoptEpoch(resp.epoch);
    conn->applyResults({*result});
    if (failed || refresh) { probeHostCapabilities(request.id, conn->server()); }
    // Only a session PUT computes the mouse grant.
    if (conn->wantsMouseControl() != conn->mouseControlGranted()) {
        reconcile(conn, conn->server());
    }
}

void WifiConnectionManager::deleteSlot(const QString& id, const int ctrlIdx) {
    const auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto request = beginSlotRequest(*conn, *connId, {}, ctrlIdx);
    const models::DiscoveredServer server = conn->server();
    http_->deleteController(server.ip, server.httpPort, *connId, ctrlIdx, deviceId_, creds->proof,
                            [this, request](const models::ControllerPutResponse& resp) {
                                onSlotDeleted(request, resp);
                            });
}

void WifiConnectionManager::onSlotDeleted(const SlotRequest& request,
                                          const models::ControllerPutResponse& resp) {
    auto* const conn = currentSlotTarget(request);
    if (conn == nullptr || resp.error.has_value()) { return; }
    conn->adoptEpoch(resp.epoch);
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
        // unpaired: trust revoked.
        conn->markStale();
        store_->forgetKey(id);
        break;
    case reducer::CloseAction::StayDown:
        // replaced (newer PUT owns session) or kicked (admin disconnect on PC):
        // stay down without auto-reconnect and keep pairing keys intact (DESK-EDGE-07).
        conn->markDisconnected();
        if (reason == proto::kCloseReasonKicked) {
            const QString label = !server.name.isEmpty() ? server.name : server.ip;
            emit connectionEvent(makeError(tr("Disconnected on %1.").arg(label)));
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
    // 401 NOT_PAIRED / BAD_PROOF, or no usable key at all. Terminal by contract,
    // so the retry curve stops here rather than hammering a revoked device.
    conn->markStale();
    store_->forgetKey(id);
    retryAttempts_.remove(id);
    lastFailure_.remove(id);
    if (intent != ConnectIntent::UserInitiated || !finishCustomFailure(id, rePairMsg())) {
        emitErrorIfUserInitiated(intent, rePairMsg());
    }
}

void WifiConnectionManager::emitErrorIfUserInitiated(ConnectIntent intent, const QString& message) {
    if (intent == ConnectIntent::UserInitiated) { emit connectionEvent(makeError(message)); }
}

void WifiConnectionManager::markStale(const QString& id) {
    if (auto* conn = connections_.value(id, nullptr)) { conn->markStale(); }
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
