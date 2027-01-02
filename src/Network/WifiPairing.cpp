// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/WifiConnectionManager.h"

#include "Network/WifiConnectionHelpers.h"

#include "Network/PairingOutcome.h"
#include "core/net/Tofu.h"
#include "core/reducer/ReversePairing.h"
#include "source/http/SatelliteTlsVerifier.h"
#include "source/net/HostAddressParser.h"
#include "source/net/HostLookup.h"

#include <QAbstractSocket>
#include <QDateTime>
#include <QHostAddress>
#include <QTimer>
#include <QtGlobal>

#include <sodium.h>

#include <algorithm>
#include <variant>

namespace dish::net {

namespace {

ConnectionEvent makeError(const QString& msg) { return {ConnectionEventKind::Error, {}, msg}; }

} // namespace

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

    source::net::lookUpHost(host, this, [cb = std::move(done)](const QStringList& addrs) mutable {
        if (cb) { cb(addrs, QString()); }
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

    if (store_->facade().installIdentity().isMixedStanding()) {
        failImmediate(installIdentityResetIncompleteMsg());
        return;
    }

    if (isIpv6Address(hostStd)) {
        failImmediate(ipv6Msg());
        return;
    }
    if (isIpv4Literal(hostStd)) {
        if (!isPrivateHostLiteral(hostStd)) {
            failImmediate(util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, trimmed));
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
            reportFailure(util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, trimmed));
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            reportFailure(util::localizedCopy(util::CopyKey::WifiHostIpv6Only, trimmed));
            return;
        case ResolvedAddressVerdict::Unresolved:
            reportFailure(util::localizedCopy(util::CopyKey::WifiHostUnresolved, trimmed));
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
        if (done) {
            done({false, {}, util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved)});
        }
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
            err = util::localizedCopy(util::CopyKey::DuplicateSavedAddress);
        } else if (res.errorToken == QLatin1String("pinConflict")) {
            err = util::localizedCopy(util::CopyKey::WifiDuplicatePinConflict);
        } else {
            err = util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved);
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
                done({false, {}, util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, trimmed)});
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
                done({false, {}, util::localizedCopy(util::CopyKey::WifiRefuseNonLocal, trimmed)});
            }
            return;
        case ResolvedAddressVerdict::RefusedIpv6Only:
            if (done) {
                done({false, {}, util::localizedCopy(util::CopyKey::WifiHostIpv6Only, trimmed)});
            }
            return;
        case ResolvedAddressVerdict::Unresolved:
            if (done) {
                done({false, {}, util::localizedCopy(util::CopyKey::WifiHostUnresolved, trimmed)});
            }
            return;
        }
    };

    lookupHost(trimmed, std::move(onLookup));
}

void WifiConnectionManager::pairWithPin(const models::DiscoveredServer& server,
                                        const QString& pin) {
    if (store_->facade().installIdentity().isMixedStanding()) {
        emit connectionEvent(makeError(installIdentityResetIncompleteMsg()));
        return;
    }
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
                            ? util::localizedCopy(util::CopyKey::WifiTooManyPinAttemptsSec,
                                                  QString::number(response.retryAfterSec))
                            : util::localizedCopy(util::CopyKey::WifiTooManyPinAttemptsGeneric);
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
                if (store_->facade().installIdentity().isMixedStanding()) {
                    conn->markDisconnected();
                    emit connectionEvent(makeError(installIdentityResetIncompleteMsg()));
                    return;
                }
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
    for (int attempt = 0; attempt < 16; ++attempt) {
        const std::uint32_t raw =
            randombytes_uniform(static_cast<std::uint32_t>(reducer::kReversePinModulus));
        const QString candidate = QString::fromStdString(reducer::formatReversePin(raw));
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
    if (store_->facade().installIdentity().isMixedStanding()) {
        clearReversePairingState();
        emit connectionEvent(makeError(installIdentityResetIncompleteMsg()));
        return;
    }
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
    if (store_->facade().installIdentity().isMixedStanding()) {
        emit connectionEvent(makeError(installIdentityResetIncompleteMsg()));
        return;
    }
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
    if (trust(id) != reducer::SatelliteTrust::NotPaired || isRemembered(id)) { return; }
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

} // namespace dish::net
