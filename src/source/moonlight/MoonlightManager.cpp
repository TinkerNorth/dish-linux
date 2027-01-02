// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightManager.h"

#include "Util/LocalizedCopy.h"
#include "core/moonlight/MoonlightHostIdentity.h"

#include "source/moonlight/MoonlightXmlParser.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "source/moonlight/MoonlightDiscovery.h"
#include "source/http/HttpExchange.h"
#include "source/moonlight/MoonlightLog.h"

#include <QHostInfo>
#include <QSet>

#include <algorithm>
#include <unordered_set>

namespace dish::source::moon {
namespace {

QString synthUuidForAddress(const QString& address) {
    return QString::fromStdString(moonlight::placeholderUuidFor(address.toStdString()));
}

// Sunshine's own "Desktop" app id, and the fallback when the host offered no
// list we could read. The host still picks its default if it disagrees.
constexpr const char* kDefaultAppId = "1";

QList<MoonlightApp> appsFromEntries(const std::vector<moonxml::AppEntry>& entries) {
    QList<MoonlightApp> apps;
    apps.reserve(static_cast<qsizetype>(entries.size()));
    for (const auto& entry : entries) {
        MoonlightApp app;
        app.id = QString::fromStdString(entry.id);
        app.title = QString::fromStdString(entry.title);
        app.hdrSupported = entry.hdrSupported;
        apps.append(app);
    }
    return apps;
}

std::vector<reducer::DiscoveredHostSignature> moonlightSignatures(const QList<MoonlightRow>& rows) {
    std::vector<reducer::DiscoveredHostSignature> out;
    out.reserve(static_cast<std::size_t>(rows.size()));
    for (const auto& r : rows) {
        out.push_back(reducer::DiscoveredHostSignature{
            r.uuid.toStdString(),
            r.name.toStdString(),
            r.address.toStdString(),
            r.httpPort,
            r.discovered,
            r.paired,
            static_cast<int>(r.trust),
        });
    }
    return out;
}

} // namespace

MoonlightManager::MoonlightManager(const std::shared_ptr<QSettings>& settings, QObject* parent,
                                   const PriorityRequester* priority, ScanFn scan,
                                   bool mixedStanding)
    : QObject(parent), settings_(settings), identityRepo_(settings, mixedStanding),
      hostRepo_(settings, mixedStanding), http_(new MoonlightHttp(this)),
      pairingFlow_(std::make_unique<MoonlightPairingFlow>(http_)), mixedStanding_(mixedStanding),
      priority_(priority), scan_(std::move(scan)) {
    discoveryMailbox_->owner = this;
    if (!mixedStanding_) { hostRepo_.dropPadNumbers(); }
    deviceName_ = QStringLiteral("Dish (%1)").arg(QHostInfo::localHostName());

    QObject::connect(pairingFlow_.get(), &MoonlightPairingFlow::pinReady, this,
                     [this](const QString&) { emit pairingChanged(); });
    QObject::connect(
        pairingFlow_.get(), &MoonlightPairingFlow::finished, this,
        [this](bool ok, const QString& reasonToken, const QString& serverCertPem) {
            const QString uuid = pairingFlow_->hostUuid();
            if (ok) {
                // Promote the discovered row to a remembered, paired host.
                auto stored = hostRepo_.get(uuid);
                repository::MoonlightHost host = stored.value_or(repository::MoonlightHost{});
                host.uuid = uuid;
                if (const auto it = discovered_.constFind(uuid); it != discovered_.constEnd()) {
                    if (host.name.isEmpty()) { host.name = it->name; }
                    host.address = it->address;
                }
                host.serverCertPem = serverCertPem;
                hostRepo_.upsert(host);
                pairingRefusedUuid_.clear();
                // A successful pairing IS a verification: the handshake proved
                // the trust the probe would have asked about.
                HostProbe& probe = probes_[uuid];
                probe.inFlight = false;
                probe.answered = true;
                probe.paired = true;
                probe.identityChanged = false;
                probe.trustRejected = false;
            } else {
                // WITH THE REASON, not just the fact. Both surfaces read
                // pairingRefusedReason() to choose their advice, and a wire
                // failure that recorded only "refused" told a user whose host
                // declined the request, or went away mid-handshake, to check
                // the code they typed. Every attempt that ends before the wire
                // already records why; one that ends on it has to as well.
                pairingRefusedUuid_ = uuid;
                pairingRefusedReason_ = reasonToken;
            }
            qCInfo(lcMoon) << "pairing with" << uuid << (ok ? "succeeded" : "failed")
                           << reasonToken;
            emit pairingChanged();
            emit pairingFinished(uuid, ok, reasonToken);
            emit rowsChanged();
        });
}

MoonlightManager::~MoonlightManager() {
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
    stopSessions();
}

void MoonlightManager::stopSessions() {
    for (auto* session : sessions_) { session->stop(); }
}

void MoonlightManager::ensureIdentityLoaded() {
    if (identityReady_) { return; }
    const auto identity = identityRepo_.ensureIdentity();
    if (!identity) { return; }
    http_->setIdentity(identity->certPem, identity->privateKeyPem, identity->uniqueId);
    identityReady_ = true;
}

// Whether the pairing flow on screen is this host's.
bool MoonlightManager::pairingWith(const QString& uuid) const {
    return pairingFlow_->active() && pairingFlow_->hostUuid() == uuid;
}

// A remembered host's row: what the record says, and what its session, if it has one, is doing.
MoonlightRow MoonlightManager::rememberedRow(const repository::MoonlightHost& host) const {
    MoonlightRow row;
    row.uuid = host.uuid;
    row.name = host.name.isEmpty() ? host.address : host.name;
    row.address = host.address;
    row.paired = host.paired();
    row.lastAppId = host.lastAppId;
    row.lastAppName = host.lastAppName;
    row.controllerType = host.controllerType;
    row.httpPort = host.httpPort;
    row.macAddress = host.macAddress;
    row.vendor = host.vendor.isEmpty() ? QStringLiteral("moonlight") : host.vendor;
    if (const auto pit = probes_.constFind(host.uuid); pit != probes_.constEnd()) {
        if (row.macAddress.isEmpty()) { row.macAddress = pit->macAddress; }
        if (!pit->vendor.isEmpty()) { row.vendor = pit->vendor; }
        row.apolloViewOnly = pit->apolloViewOnly;
        row.probeAnswered = pit->answered && !pit->identityChanged && !pit->trustRejected;
    }
    const auto* session = sessions_.value(host.uuid, nullptr);
    if (session != nullptr) {
        row.link = session->linkState();
        row.playStreaming = session->isPlayStreaming();
        // ONLY WHAT IS ACTUALLY RIDING THE HOST. The pads stay attached to
        // a session that has been stopped, because their bindings are
        // durable intent and a restart re-announces every one of them. The
        // row's count is not that: it feeds the "In use by N" chip, and a
        // host whose session was quit, dropped or ended is in use by
        // nobody however many bindings still point at it.
        if (row.link == MoonlightLinkState::Live) {
            row.controllers = static_cast<int>(session->controllerCount());
        }
    }
    row.discovered = discovered_.contains(host.uuid);
    row.trust = moonlight::hostTrust(uiInputs(host.uuid, QString()));
    row.phase = pairingWith(host.uuid)
                    ? moonlight::HostPhase::Pairing
                    : moonlight::hostPhaseFor(session != nullptr ? session->machineState()
                                                                 : moonlight::SessionState{},
                                              row.trust != moonlight::HostTrust::NotPaired,
                                              session != nullptr && session->everStarted());
    return row;
}

// A host found on the network and not remembered: the discovery record as it stands, with the
// trust and the phase a host nobody has paired can have.
MoonlightRow MoonlightManager::discoveredRow(MoonlightRow row) const {
    row.trust = moonlight::hostTrust(uiInputs(row.uuid, QString()));
    row.phase = pairingWith(row.uuid) ? moonlight::HostPhase::Pairing : moonlight::HostPhase::Idle;
    return row;
}

QList<MoonlightRow> MoonlightManager::rows() const {
    QList<MoonlightRow> out;
    QSet<QString> seen;
    for (const auto& host : hostRepo_.all()) {
        out.append(rememberedRow(host));
        seen.insert(host.uuid);
    }
    for (auto it = discovered_.constBegin(); it != discovered_.constEnd(); ++it) {
        if (seen.contains(it.key())) { continue; }
        out.append(discoveredRow(it.value()));
    }
    std::sort(out.begin(), out.end(),
              [](const MoonlightRow& a, const MoonlightRow& b) { return a.name < b.name; });
    return out;
}

bool MoonlightManager::knows(const QString& uuid) const {
    if (uuid.isEmpty()) { return false; }
    return hostRepo_.get(uuid).has_value() || discovered_.contains(uuid);
}

std::optional<MoonlightRow> MoonlightManager::row(const QString& uuid) const {
    for (const auto& row : rows()) {
        if (row.uuid == uuid) { return row; }
    }
    return std::nullopt;
}

void MoonlightManager::stopDiscovery() {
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

void MoonlightManager::startDiscovery(bool force) {
    if (scanning_) {
        if (!force) {
            qCDebug(lcMoon) << "discovery already running; coalesced";
            return;
        }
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
            const QList<DiscoveredMoonlightHost> found =
                scan ? scan(cancel.get())
                     : MoonlightDiscovery::discover(MoonlightDiscovery::kDefaultTimeoutMs,
                                                    cancel.get());
            {
                std::lock_guard<std::mutex> lock(mailbox->mtx);
                if (mailbox->owner != nullptr && gen >= mailbox->pendingGen) {
                    mailbox->pendingGen = gen;
                    mailbox->pendingResults = found;
                    QMetaObject::invokeMethod(mailbox->owner, "drainPendingDiscovery",
                                              Qt::QueuedConnection);
                }
            }
            done->store(true, std::memory_order_release);
        })});
}

void MoonlightManager::reapFinishedDiscoveryWorkers() {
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

void MoonlightManager::drainPendingDiscovery() {
    reapFinishedDiscoveryWorkers();
    std::uint64_t gen = 0;
    std::optional<QList<DiscoveredMoonlightHost>> found;
    {
        std::lock_guard<std::mutex> lock(discoveryMailbox_->mtx);
        gen = discoveryMailbox_->pendingGen;
        found = std::move(discoveryMailbox_->pendingResults);
        discoveryMailbox_->pendingResults.reset();
    }
    if (!found.has_value() || gen != discoveryGeneration_) { return; }
    scanning_ = false;
    onDiscovered(*found);
    emit scanningChanged();
}

void MoonlightManager::onDiscovered(const QList<DiscoveredMoonlightHost>& hosts) {
    const auto before = moonlightSignatures(rows());
    std::vector<std::string> seenIds;
    seenIds.reserve(static_cast<std::size_t>(hosts.size()));
    for (const auto& found : hosts) {
        // ONE HOST, ONE ID, and the address is it. mDNS here advertises no
        // uniqueid, so the address is the only identifier both the found and
        // the typed-in routes have on first contact; keying on it everywhere
        // means a record, a pin and a binding never disagree about which host
        // they mean. serverinfo's uuid is read for the REPLACED check and
        // never promoted to a key, because a rekey would have to migrate all
        // three at once. The cost is that a host which moves address arrives
        // as a new row, which is the same trade the satellite pool makes.
        const QString key = synthUuidForAddress(found.address);
        MoonlightRow row;
        row.uuid = key;
        row.name = found.name;
        row.address = found.address;
        row.httpPort = found.httpPort;
        row.discovered = true;
        discovered_.insert(key, row);
        seenIds.push_back(key.toStdString());
    }
    // Prune offline discovered hosts after 2 consecutive missed sweeps (D-83)
    // so transient single-sweep mDNS drops don't flicker while dead hosts
    // never linger indefinitely. Any host currently pairing stays pinned.
    std::unordered_set<std::string> pinnedIds;
    if (pairingFlow_->active() && !pairingFlow_->hostUuid().isEmpty()) {
        pinnedIds.insert(pairingFlow_->hostUuid().toStdString());
    }
    const auto pruned = reducer::advanceDiscoveryGrace(discoveredMisses_, seenIds, pinnedIds);
    for (const auto& pid : pruned) { discovered_.remove(QString::fromStdString(pid)); }
    const auto after = moonlightSignatures(rows());
    qCInfo(lcMoon) << "discovery found" << hosts.size() << "host(s)";
    if (!reducer::discoveredHostListsEqual(before, after)) { emit rowsChanged(); }
}

void MoonlightManager::addManualHost(const QString& address, const QString& name, int httpPort,
                                     int httpsPort) {
    const QString key = synthUuidForAddress(address);
    MoonlightRow row;
    row.uuid = key;
    row.name = name.isEmpty() ? address : name;
    row.address = address;
    row.httpPort = httpPort;
    row.discovered = true;
    discovered_.insert(key, row);
    discoveredMisses_[key.toStdString()] = 0;
    // Persist the ports on a stub host so a later pair() has them.
    repository::MoonlightHost stub;
    stub.uuid = key;
    stub.name = row.name;
    stub.address = address;
    stub.httpPort = httpPort;
    stub.httpsPort = httpsPort;
    hostRepo_.upsert(stub);
    qCInfo(lcMoon) << "added host by address" << address << httpPort << httpsPort;
    emit rowsChanged();
    // AND ASK IT WHAT IT IS. Typing an address is a question, and a row that
    // appears without one is a claim nobody checked: the user gets the same
    // "Not paired" whether the machine answered, refused, or is not there at
    // all. The hosts screen probes every row it already has when it opens, so
    // a row added afterwards is the one case nothing would ever ask about.
    probe(key);
}

void MoonlightManager::cancelCustomProbe() { ++customProbeGen_; }

void MoonlightManager::probeAndAddManualHost(const QString& address, const QString& name,
                                             int httpPort, int httpsPort,
                                             CustomProbeCallback done) {
    const QString trimmedAddress = address.trimmed();
    const QString trimmedName = name.trimmed();
    const int effectiveHttpPort = httpPort > 0 ? httpPort : 47989;
    const int effectiveHttpsPort = httpsPort > 0 ? httpsPort : 47984;
    if (trimmedAddress.isEmpty()) {
        if (done) { done(false, reducer::TransportFailure::Unreachable, 0); }
        return;
    }

    ensureIdentityLoaded();
    const std::uint64_t gen = ++customProbeGen_;
    http_->getPlainResult(
        trimmedAddress, effectiveHttpPort, QStringLiteral("/serverinfo"), QUrlQuery(),
        [this, gen, trimmedAddress, trimmedName, effectiveHttpPort, effectiveHttpsPort,
         done = std::move(done)](int status, reducer::TransportFailure failure,
                                 const QByteArray& body) {
            if (gen != customProbeGen_) { return; }
            const std::optional<moonxml::ServerInfo> info =
                status == 200 ? moonxml::parseServerInfo(body.toStdString())
                              : std::optional<moonxml::ServerInfo>{};
            if (!info) {
                qCInfo(lcMoon) << "custom Moonlight probe of" << trimmedAddress << "failed; HTTP"
                               << status;
                if (done) { done(false, failure, status); }
                return;
            }

            const QString effectiveName = !trimmedName.isEmpty() ? trimmedName
                                          : !info->hostname.empty()
                                              ? QString::fromStdString(info->hostname)
                                              : trimmedAddress;
            const int resolvedHttpsPort = (effectiveHttpsPort == 47984 && info->httpsPort > 0)
                                              ? info->httpsPort
                                              : effectiveHttpsPort;

            const QString key = synthUuidForAddress(trimmedAddress);
            MoonlightRow row;
            row.uuid = key;
            row.name = effectiveName;
            row.address = trimmedAddress;
            row.httpPort = effectiveHttpPort;
            row.discovered = true;
            discovered_.insert(key, row);
            discoveredMisses_[key.toStdString()] = 0;

            const auto existing = hostRepo_.get(key);
            repository::MoonlightHost stub;
            stub.uuid = key;
            stub.name = effectiveName;
            stub.address = trimmedAddress;
            stub.httpPort = effectiveHttpPort;
            stub.httpsPort = resolvedHttpsPort;
            hostRepo_.upsert(stub);

            if (existing && existing->paired()) {
                emit rowsChanged();
                probe(key);
            } else {
                HostProbe& verdict = probes_[key];
                verdict.inFlight = false;
                verdict.answered = true;
                verdict.paired = false;
                verdict.identityChanged = false;
                verdict.trustRejected = false;
                verdict.appVersion = QString::fromStdString(info->appVersion);
                finishProbe(key);
            }
            qCInfo(lcMoon) << "custom Moonlight probe succeeded for" << trimmedAddress
                           << effectiveHttpPort << resolvedHttpsPort;
            if (done) { done(true, reducer::TransportFailure::None, status); }
        });
}

// A Pair that ends before the wire is still an ANSWER. It records the refusal
// so hostTrust and sessionUiState can render PairingRefused, says why in the
// log, and re-emits the row set; without all three the PIN sheet sits on an
// indeterminate spinner and four empty digit cells forever, which is exactly
// what "I pressed Pair and nothing happened" looks like from the outside.
void MoonlightManager::refusePairing(const QString& uuid, const QString& reasonToken) {
    pairingRefusedUuid_ = uuid;
    pairingRefusedReason_ = reasonToken;
    qCWarning(lcMoon) << "pairing with" << uuid << "refused before the wire:" << reasonToken;
    emit pairingChanged();
    emit pairingFinished(uuid, false, reasonToken);
    emit rowsChanged();
}

void MoonlightManager::rememberDestination(const QString& uuid) {
    if (uuid.isEmpty() || hostRepo_.get(uuid)) { return; }
    const auto it = discovered_.constFind(uuid);
    if (it == discovered_.constEnd()) {
        qCWarning(lcMoon) << "cannot remember" << uuid << ": no address on file for it";
        return;
    }
    // Unpaired on purpose: this records INTEREST, not trust. The anchor is
    // still only ever written by a pairing handshake that verified it.
    repository::MoonlightHost host;
    host.uuid = uuid;
    host.name = it->name;
    host.address = it->address;
    hostRepo_.upsert(host);
    qCInfo(lcMoon) << "remembered" << uuid << "at" << it->address << "as a binding destination";
}

void MoonlightManager::pair(const QString& uuid) {
    pairingRefusedUuid_.clear();
    pairingRefusedReason_.clear();
    if (uuid.isEmpty()) {
        qCWarning(lcMoon) << "pair called with no host";
        return;
    }
    if (mixedStanding_) {
        refusePairing(uuid, QStringLiteral("crypto"));
        return;
    }
    ensureIdentityLoaded();
    if (!identityReady_) {
        refusePairing(uuid, QStringLiteral("crypto"));
        return;
    }
    QString address;
    int httpPort = 47989;
    int httpsPort = 47984;
    if (const auto host = hostRepo_.get(uuid)) {
        address = host->address;
        httpPort = host->httpPort;
        httpsPort = host->httpsPort;
    } else if (const auto it = discovered_.constFind(uuid); it != discovered_.constEnd()) {
        address = it->address;
    }
    // The forgotten-then-paired case: a Forget drops both the remembered row
    // and the discovered one, so a sheet still holding the old id has nowhere
    // to dial. It has to SAY so rather than open on a PIN that never arrives.
    if (address.isEmpty()) {
        refusePairing(uuid, QStringLiteral("unreachable"));
        return;
    }
    const auto identity = identityRepo_.identity();
    if (!identity) {
        refusePairing(uuid, QStringLiteral("crypto"));
        return;
    }
    qCInfo(lcMoon) << "pairing with" << uuid << "at" << address << httpPort << httpsPort;
    pairingFlow_->start(uuid, address, httpPort, httpsPort, identity->certPem,
                        identity->privateKeyPem, deviceName_);
    emit pairingChanged();
}

void MoonlightManager::cancelPairing() {
    qCInfo(lcMoon) << "pairing with" << pairingFlow_->hostUuid() << "cancelled by the user";
    pairingFlow_->cancel();
    pairingRefusedUuid_.clear();
    pairingRefusedReason_.clear();
    emit pairingChanged();
}

bool MoonlightManager::pairingRefused(const QString& uuid) const {
    return !uuid.isEmpty() && pairingRefusedUuid_ == uuid;
}

QString MoonlightManager::pairingRefusedReason(const QString& uuid) const {
    return pairingRefused(uuid) ? pairingRefusedReason_ : QString();
}

// Where a probe goes: the remembered record when there is one, the discovered row otherwise.
// Null when neither has an address, which is a host there is nothing to ask.
std::optional<MoonlightManager::ProbeTarget>
MoonlightManager::probeTargetFor(const QString& uuid) const {
    ProbeTarget target;
    const auto stored = hostRepo_.get(uuid);
    if (stored) {
        target.address = stored->address;
        target.httpPort = stored->httpPort;
        target.httpsPort = stored->httpsPort;
        target.rememberedUuid = stored->uuid;
        target.remembered = stored->paired();
        target.serverCertPem = stored->serverCertPem;
    } else if (const auto it = discovered_.constFind(uuid); it != discovered_.constEnd()) {
        target.address = it->address;
        if (it->httpPort > 0) { target.httpPort = it->httpPort; }
    }
    if (target.address.isEmpty()) { return std::nullopt; }
    return target;
}

void MoonlightManager::finishProbe(const QString& uuid) {
    emit probeFinished(uuid);
    emit rowsChanged();
}

// The plaintext answer settles reachability and identity, and settles pairing too when there is no
// certificate to ask with, or the host is not the one it would fit. Only a remembered host that is
// still itself goes on to the TLS question.
void MoonlightManager::onPlainServerInfo(const QString& uuid, const ProbeTarget& target,
                                         quint64 epoch, int status, const QByteArray& body) {
    if (epochOf(uuid) != epoch) {
        // Forgotten while this was in flight. probes_[uuid] would INSERT, handing a stranger the
        // verdict of the host it used to be, so the answer is dropped instead.
        qCInfo(lcMoon) << "probe reply for" << target.address << "arrived after a forget";
        return;
    }
    HostProbe& result = probes_[uuid];
    const std::optional<moonxml::ServerInfo> info =
        status == 200 ? moonxml::parseServerInfo(body.toStdString())
                      : std::optional<moonxml::ServerInfo>{};
    if (!info) {
        result.inFlight = false;
        result.answered = false;
        qCInfo(lcMoon) << "probe of" << target.address << "did not answer; HTTP" << status;
        finishProbe(uuid);
        return;
    }
    result.appVersion = QString::fromStdString(info->appVersion);
    result.macAddress = QString::fromStdString(info->mac);
    result.vendor = QString::fromLatin1(moonproto::hostVendorToken(info->vendor));
    result.apolloViewOnly = info->isApolloViewOnly();
    int effectiveHttpsPort = target.httpsPort;
    if (auto stored = hostRepo_.get(uuid); stored.has_value()) {
        bool dirty = false;
        if (info->httpsPort > 0 && stored->httpsPort != info->httpsPort) {
            effectiveHttpsPort = info->httpsPort;
            stored->httpsPort = effectiveHttpsPort;
            dirty = true;
        }
        if (!result.macAddress.isEmpty() && stored->macAddress != result.macAddress) {
            stored->macAddress = result.macAddress;
            dirty = true;
        }
        if (info->vendor != moonproto::HostVendor::Unknown && stored->vendor != result.vendor) {
            stored->vendor = result.vendor;
            dirty = true;
        }
        if (dirty) { hostRepo_.put(uuid, *stored); }
    } else if (info->httpsPort > 0) {
        effectiveHttpsPort = info->httpsPort;
    }
    result.identityChanged =
        moonlight::hostIdentityChanged(target.rememberedUuid.toStdString(), info->uuid);
    if (!target.remembered || result.identityChanged) {
        result.answered = true;
        result.inFlight = false;
        result.paired = false;
        qCInfo(lcMoon) << "probe of" << target.address << "answered; paired false identity"
                       << (result.identityChanged ? "changed" : "same");
        finishProbe(uuid);
        return;
    }
    // Not answered yet: the plaintext half says the host is there, and whether the pairing
    // stands is the mutual-TLS half's to say.
    http_->getTls(
        target.address, effectiveHttpsPort, QStringLiteral("/serverinfo"), QUrlQuery(),
        target.serverCertPem,
        [this, uuid, address = target.address, epoch](int tlsStatus, const QByteArray& tlsBody) {
            onTlsServerInfo(uuid, address, epoch, tlsStatus, tlsBody);
        });
}

// The plaintext port answered a moment ago, so a TLS call that does not is the host declining the
// certificate: that is what trustRejected records.
void MoonlightManager::onTlsServerInfo(const QString& uuid, const QString& address, quint64 epoch,
                                       int status, const QByteArray& body) {
    if (epochOf(uuid) != epoch) {
        qCInfo(lcMoon) << "probe reply for" << address << "arrived after a forget";
        return;
    }
    HostProbe& verdict = probes_[uuid];
    verdict.inFlight = false;
    verdict.answered = true;
    const auto secure = status == 200 ? moonxml::parseServerInfo(body.toStdString())
                                      : std::optional<moonxml::ServerInfo>{};
    verdict.paired = secure && secure->pairStatus == 1;
    verdict.trustRejected = !verdict.paired;
    if (secure) {
        verdict.apolloViewOnly = secure->isApolloViewOnly();
        if (!secure->mac.empty()) { verdict.macAddress = QString::fromStdString(secure->mac); }
        if (secure->vendor != moonproto::HostVendor::Unknown) {
            verdict.vendor = QString::fromLatin1(moonproto::hostVendorToken(secure->vendor));
        }
    }
    qCInfo(lcMoon) << "probe of" << address << "over TLS: paired" << verdict.paired << "HTTP"
                   << status;
    finishProbe(uuid);
}

QString MoonlightManager::serverAppVersion(const QString& uuid) const {
    const auto it = probes_.constFind(uuid);
    if (it == probes_.constEnd()) { return {}; }
    return it->appVersion;
}

// PLAINTEXT FIRST, for reachability and identity only. Its PairStatus is not an answer about
// pairing: Sunshine computes that field on the mutual-TLS route alone and hands every plaintext
// caller a 0, its own paired devices included, so reading it here rendered every paired host
// "trust lost" until the app list happened to prove otherwise. The trust question goes over TLS,
// for a host there is a certificate to ask it with; `currentgame` / `state` from this port describe
// nobody, so they are not read here at all.
void MoonlightManager::probe(const QString& uuid) {
    if (probingGuard_.contains(uuid)) {
        qCDebug(lcMoon) << "probe of" << uuid << "re-entered synchronously; ignored";
        return;
    }
    probingGuard_.insert(uuid);
    struct Guard {
        QSet<QString>* set;
        QString key;
        ~Guard() { set->remove(key); }
    };
    const Guard guard{&probingGuard_, uuid};

    const auto target = probeTargetFor(uuid);
    if (!target) {
        // Nothing to ask, so probeFinished has to fire anyway: a caller that waits for it (the
        // host screen re-probes every row on open) would otherwise sit on Checking for a host that
        // no longer exists.
        qCWarning(lcMoon) << "probe of" << uuid << "skipped: no address on file";
        emit probeFinished(uuid);
        return;
    }

    HostProbe& probe = probes_[uuid];
    if (probe.inFlight) {
        qCDebug(lcMoon) << "probe of" << target->address << "already in flight; coalesced";
        return;
    }
    probe.inFlight = true;
    emit rowsChanged();

    ensureIdentityLoaded();
    const quint64 epoch = epochOf(uuid);
    http_->getPlain(target->address, target->httpPort, QStringLiteral("/serverinfo"), QUrlQuery(),
                    [this, uuid, resolved = *target, epoch](int status, const QByteArray& body) {
                        onPlainServerInfo(uuid, resolved, epoch, status, body);
                    });
}

// A 401 is the host saying it does not know this client any more, which is trust lost and not a
// transport fault.
void MoonlightManager::onAppListRefused(const QString& uuid, const QString& address, int status,
                                        const std::optional<moonxml::Status>& refusal) {
    appCache_[uuid].failed = true;
    if (status == 401 || (refusal && refusal->code == 401)) { probes_[uuid].trustRejected = true; }
    qCWarning(lcMoon) << "applist on" << address << "HTTP" << status;
    emit appsChanged(uuid);
    emit rowsChanged();
}

// A reply we could read is proof of trust: the mutual-TLS handshake behind it is exactly what
// pairing establishes.
void MoonlightManager::onAppListRead(const QString& uuid, const QString& address,
                                     const std::vector<moonxml::AppEntry>& entries) {
    HostProbe& probe = probes_[uuid];
    probe.answered = true;
    probe.paired = true;
    probe.trustRejected = false;

    AppCache& result = appCache_[uuid];
    result.apps = appsFromEntries(entries);
    result.read = true;
    result.failed = false;
    qCInfo(lcMoon) << "applist on" << address << "returned" << result.apps.size() << "apps";
    emit appsChanged(uuid);
    emit rowsChanged();
}

// A pick the host no longer lists is the binding flow's to name (PickRemoved), never launched or
// replaced.
bool MoonlightManager::pickRemoved(const repository::MoonlightHost& host) const {
    const QString pick = host.lastAppId;
    if (pick.isEmpty()) { return false; }
    const auto it = appCache_.constFind(host.uuid);
    const bool listRead = it != appCache_.constEnd() && it->read;
    if (!listRead) { return false; }
    const bool stillListed =
        std::any_of(it->apps.cbegin(), it->apps.cend(),
                    [&pick](const MoonlightApp& app) { return app.id == pick; });
    return !stillListed;
}

void MoonlightManager::onAppListReply(const QString& uuid, quint64 epoch, const QString& address,
                                      int status, const QByteArray& body) {
    if (epochOf(uuid) != epoch) {
        // As in probe(): both appCache_ and probes_ are written through operator[], so a reply that
        // outlived a Forget would re-create what the Forget dropped.
        qCInfo(lcMoon) << "applist reply for" << address << "outlived a forget";
        return;
    }
    appCache_[uuid].inFlight = false;
    const std::string xml = body.toStdString();
    const auto refusal = moonxml::parseStatus(xml);
    if (status != 200 || !refusal.has_value() || !refusal->ok()) {
        onAppListRefused(uuid, address, status, refusal);
        return;
    }
    const auto parsedApps = moonxml::parseAppList(xml);
    if (!parsedApps.has_value()) {
        onAppListRefused(uuid, address, status, refusal);
        return;
    }
    onAppListRead(uuid, address, *parsedApps);
}

void MoonlightManager::refreshApps(const QString& uuid) {
    if (refreshingAppsGuard_.contains(uuid)) {
        qCDebug(lcMoon) << "applist on" << uuid << "re-entered synchronously; ignored";
        return;
    }
    refreshingAppsGuard_.insert(uuid);
    struct Guard {
        QSet<QString>* set;
        QString key;
        ~Guard() { set->remove(key); }
    };
    const Guard guard{&refreshingAppsGuard_, uuid};

    ensureIdentityLoaded();
    const auto host = hostRepo_.get(uuid);
    const bool existed = appCache_.contains(uuid);
    AppCache& cache = appCache_[uuid];
    if (!host || !host->paired()) {
        // The app list is HTTPS and paired-only; saying "no apps" here would present a 404 as a
        // fact about the host. Only notify on a real transition so repeated refreshes against an
        // unpaired host stay silent instead of spinning observers.
        const bool changed = !existed || cache.inFlight || cache.read || !cache.failed;
        cache.inFlight = false;
        cache.read = false;
        cache.failed = true;
        qCInfo(lcMoon) << "applist on" << uuid << "not attempted: host is not paired";
        if (changed) { emit appsChanged(uuid); }
        return;
    }
    if (cache.inFlight) {
        qCDebug(lcMoon) << "applist on" << host->address << "already in flight; coalesced";
        return;
    }
    cache.inFlight = true;
    cache.failed = false;
    emit appsChanged(uuid);

    const quint64 epoch = epochOf(uuid);
    http_->getTls(host->address, host->httpsPort, QStringLiteral("/applist"), QUrlQuery(),
                  host->serverCertPem,
                  [this, uuid, epoch, address = host->address](int status, const QByteArray& body) {
                      onAppListReply(uuid, epoch, address, status, body);
                  });
}

QList<MoonlightApp> MoonlightManager::apps(const QString& uuid) const {
    const auto it = appCache_.constFind(uuid);
    if (it == appCache_.constEnd()) { return {}; }
    return it->apps;
}

MoonlightSession* MoonlightManager::ensureSession(const repository::MoonlightHost& host) {
    if (auto* existing = sessions_.value(host.uuid, nullptr)) { return existing; }
    auto* session = new MoonlightSession(http_, host, this, priority_);
    wireSession(session, host.uuid);
    sessions_.insert(host.uuid, session);
    return session;
}

void MoonlightManager::wireSession(MoonlightSession* session, const QString& uuid) {
    QObject::connect(session, &MoonlightSession::linkStateChanged, this,
                     &MoonlightManager::rowsChanged);
    QObject::connect(session, &MoonlightSession::failed, this,
                     [this, session, uuid](const QString& reasonToken) {
                         // A session already out of the table is one forget()
                         // is tearing down. Its verdict is about a host that no
                         // longer exists, and probes_[uuid] would insert it.
                         if (sessions_.value(uuid, nullptr) != session) {
                             qCInfo(lcMoon)
                                 << "session on" << uuid << "failed after a forget:" << reasonToken;
                             return;
                         }
                         qCWarning(lcMoon) << "session on" << uuid << "failed:" << reasonToken;
                         if (reasonToken == QLatin1String("trustLost") ||
                             reasonToken == QLatin1String("notPaired")) {
                             probes_[uuid].trustRejected = true;
                         }
                         emit sessionFailed(uuid, reasonToken);
                         emit rowsChanged();
                     });
    // Both run on the session's control stream thread, so they read nothing of this object's but
    // the sinks, which are installed before any session exists. A host forgotten under a late
    // event has had its slots unbound first, and the router has no route for it.
    session->setRumbleHandler([this, host = uuid.toStdString()](
                                  std::uint8_t number, std::uint16_t strong, std::uint16_t weak) {
        if (rumbleSink_) { rumbleSink_(host, number, strong, weak); }
    });
    session->setLedHandler([this, host = uuid.toStdString()](std::uint8_t number, std::uint8_t r,
                                                             std::uint8_t g, std::uint8_t b) {
        if (ledSink_) { ledSink_(host, number, r, g, b); }
    });
    session->setTriggerEffectsHandler(
        [this, host = uuid.toStdString()](std::uint8_t number,
                                          const std::array<std::uint8_t, 11>& left,
                                          const std::array<std::uint8_t, 11>& right) {
            if (triggerEffectsSink_) { triggerEffectsSink_(host, number, left, right); }
        });
    session->setPlayerLedsHandler(
        [this, host = uuid.toStdString()](std::uint8_t number, std::uint8_t ledMask) {
            if (playerLedsSink_) { playerLedsSink_(host, number, ledMask); }
        });
    QObject::connect(session, &MoonlightSession::hdrModeChanged, this,
                     [this, uuid](bool enabled) { emit playHdrModeChanged(uuid, enabled); });
    QObject::connect(session, &MoonlightSession::reconfigureFinished, this,
                     [this, uuid](bool ok) { emit playReconfigureFinished(uuid, ok); });
}

void MoonlightManager::fetchAppAsset(const QString& uuid, const QString& appId, AppAssetCb cb) {
    if (!cb) { return; }
    const auto host = hostRepo_.get(uuid);
    if (!host.has_value() || !host->paired() || appId.isEmpty()) {
        cb(0, {});
        return;
    }
    ensureIdentityLoaded();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("appid"), appId);
    query.addQueryItem(QStringLiteral("AssetType"), QStringLiteral("2"));
    query.addQueryItem(QStringLiteral("AssetIdx"), QStringLiteral("0"));
    http_->getTls(
        host->address, host->httpsPort, QStringLiteral("/appasset"), query, host->serverCertPem,
        [cb = std::move(cb)](int status, const QByteArray& body) { cb(status, body); },
        MoonlightHttp::kDefaultTimeoutMs, http::kArtMaxResponseBytes);
}

bool MoonlightManager::startPlayApp(const QString& uuid, const QString& appId,
                                    const QString& appName,
                                    const moonrtsp::StreamConfig& streamConfig,
                                    screen::VideoFrameExchange* frameExchange,
                                    const screen::VideoCapabilities& videoCaps,
                                    PriorityRequester* mediaPriority) {
    const auto host = hostRepo_.get(uuid);
    if (!host.has_value() || !host->paired() || frameExchange == nullptr) { return false; }
    if (!activePlayUuid_.isEmpty() && activePlayUuid_ != uuid) { stopPlayApp(); }
    ensureIdentityLoaded();
    MoonlightSession* session = ensureSession(*host);
    if (session == nullptr) { return false; }
    activePlayUuid_ = uuid;
    const QString effectiveAppId = appId.isEmpty() ? QString::fromLatin1(kDefaultAppId) : appId;
    setLastApp(uuid, effectiveAppId, appName);
    session->startPlayStream(effectiveAppId, appName, streamConfig, frameExchange, videoCaps,
                             mediaPriority);
    emit rowsChanged();
    return true;
}

bool MoonlightManager::reconfigurePlayApp(const QString& uuid,
                                          const moonrtsp::StreamConfig& streamConfig) {
    if (uuid.isEmpty() || activePlayUuid_ != uuid) { return false; }
    auto* session = sessions_.value(uuid, nullptr);
    if (session == nullptr) { return false; }
    const bool ok = session->reconfigurePlayStream(streamConfig);
    if (ok) { emit rowsChanged(); }
    return ok;
}

bool MoonlightManager::activePlayHdr10() const noexcept {
    if (activePlayUuid_.isEmpty()) { return false; }
    const auto* session = sessions_.value(activePlayUuid_, nullptr);
    return session != nullptr && session->hdr10Active();
}

moonwire::HdrMetadata MoonlightManager::activePlayHdrMetadata() const noexcept {
    if (activePlayUuid_.isEmpty()) { return {}; }
    const auto* session = sessions_.value(activePlayUuid_, nullptr);
    return session != nullptr ? session->hdrMetadata() : moonwire::HdrMetadata{};
}

bool MoonlightManager::activePlayReconfiguring() const noexcept {
    if (activePlayUuid_.isEmpty()) { return false; }
    const auto* session = sessions_.value(activePlayUuid_, nullptr);
    return session != nullptr && session->isReconfiguring();
}

void MoonlightManager::stopPlayApp() {
    if (activePlayUuid_.isEmpty()) { return; }
    const QString prev = activePlayUuid_;
    activePlayUuid_.clear();
    if (auto* session = sessions_.value(prev, nullptr)) { session->stop(/*handBackApp=*/false); }
    emit rowsChanged();
}

void MoonlightManager::setPlayAudioMuted(bool muted) noexcept {
    if (activePlayUuid_.isEmpty()) { return; }
    if (auto* session = sessions_.value(activePlayUuid_, nullptr)) {
        session->setLocalAudioMuted(muted);
    }
}

bool MoonlightManager::activePlayAudioMuted() const noexcept {
    if (activePlayUuid_.isEmpty()) { return false; }
    const auto* session = sessions_.value(activePlayUuid_, nullptr);
    return session != nullptr && session->localAudioMuted();
}

const dish::screen::ViewerCounters* MoonlightManager::activePlayCounters() const noexcept {
    if (activePlayUuid_.isEmpty()) { return nullptr; }
    const auto* session = sessions_.value(activePlayUuid_, nullptr);
    return session != nullptr ? session->activePlayCounters() : nullptr;
}

void MoonlightManager::ensureSessionRunning(MoonlightSession* session,
                                            const repository::MoonlightHost& host) {
    if (!moonlight::sessionNeedsStart(session->machineState().phase)) { return; }
    if (pickRemoved(host)) {
        qCWarning(lcMoon)
            << "not launching" << host.lastAppId << "on" << host.uuid
            << ": the host no longer lists it; nothing starts until another is picked";
        return;
    }
    QString appId = host.lastAppId;
    QString appName = host.lastAppName;
    if (appId.isEmpty()) {
        // Whatever the host lists first, which is what the copy promises when
        // the user made no pick; the bare default id only when we read no list.
        const auto listed = apps(host.uuid);
        if (!listed.isEmpty()) {
            appId = listed.front().id;
            appName = listed.front().title;
        } else {
            appId = QString::fromLatin1(kDefaultAppId);
        }
    }
    session->start(appId, appName);
}

std::optional<std::uint8_t>
MoonlightManager::bindController(const QString& slotId, const QString& uuid, int storedType,
                                 const moonlight::SourceCapabilities& source) {
    if (slotId.isEmpty() || uuid.isEmpty()) {
        qCWarning(lcMoon) << "bind refused: slot" << slotId << "host" << uuid;
        return std::nullopt;
    }
    // A slot drives exactly one destination.
    if (const QString prior = bindings_.value(slotId); !prior.isEmpty() && prior != uuid) {
        unbindController(slotId);
    }
    // The four-pad ceiling is a property of the HOST, not of the session, so it
    // is enforced before a session exists too: an unpaired host that already
    // carries four bindings has no room for a fifth either.
    if (bindings_.value(slotId) != uuid) {
        int others = 0;
        for (auto it = bindings_.constBegin(); it != bindings_.constEnd(); ++it) {
            if (it.value() == uuid) { ++others; }
        }
        if (others >= moonlight::kMaxPads) {
            qCWarning(lcMoon) << "host" << uuid << "already carries" << others
                              << "bindings; refusing" << slotId;
            return std::nullopt;
        }
    }
    bindings_.insert(slotId, uuid);

    ensureIdentityLoaded();
    // A destination the user picked stops being a scan result and becomes a
    // record. A binding on a host that lives only in the discovered set would
    // name nothing the moment the sweep that found it is replaced.
    rememberDestination(uuid);
    const auto host = hostRepo_.get(uuid);
    if (!host || !host->paired()) {
        // The binding stands; the session waits for trust. Nothing about the
        // host's state may refuse to record what the user asked for.
        qCInfo(lcMoon) << "binding" << slotId << "to unpaired host" << uuid
                       << "; the session waits for pairing";
        emit rowsChanged();
        return std::nullopt;
    }
    auto* session = ensureSession(*host);
    // Re-binding a slot that already holds a number is a RESTART, not a second
    // pad: the number stands, the host is told about the pad the binding now asks
    // for, and the session is asked to run again, which is what Reconnect after
    // a drop means.
    auto number = session->reannounceController(slotId, storedType, source);
    if (!number) { number = session->attachController(slotId, storedType, source); }
    if (!number) {
        // Four pads already ride this host; the binding is not recorded,
        // because there is no controller number for it to use.
        bindings_.remove(slotId);
        qCWarning(lcMoon) << "host" << uuid << "already carries" << session->controllerCount()
                          << "controllers; refusing" << slotId;
        emit rowsChanged();
        return std::nullopt;
    }
    readMotionSwitch(slotId);
    readTouchpadPick(*session, *number, uuid, storedType, source);
    ensureSessionRunning(session, *host);
    qCInfo(lcMoon) << "bound" << slotId << "to" << uuid << "as controller" << *number;
    emit rowsChanged();
    return number;
}

void MoonlightManager::unbindController(const QString& slotId) {
    const QString uuid = bindings_.take(slotId);
    if (uuid.isEmpty()) {
        qCDebug(lcMoon) << "unbind of" << slotId << "is a no-op: no Moonlight binding on it";
        return;
    }
    qCInfo(lcMoon) << "unbinding" << slotId << "from" << uuid;
    auto* session = sessions_.value(uuid, nullptr);
    if (session == nullptr) {
        // A binding that never got a session, which is every binding made
        // before its host was paired. The intent is retired and that is all.
        emit rowsChanged();
        return;
    }
    if (session->detachController(slotId) == 0) {
        // The last controller has left, so nothing is riding the app any more:
        // hand it back rather than strand it on the host.
        session->stop(/*handBackApp=*/true);
    }
    emit rowsChanged();
}

std::vector<repository::MoonlightBinding> MoonlightManager::standingBindings() const {
    return hostRepo_.bindings();
}

std::optional<repository::MoonlightBinding>
MoonlightManager::standingBinding(const QString& slotId) const {
    return hostRepo_.binding(slotId);
}

void MoonlightManager::rememberBinding(const repository::MoonlightBinding& binding) {
    if (!binding.isValid()) {
        qCWarning(lcMoon) << "standing binding refused: slot" << binding.slotId << "host"
                          << binding.hostUuid << "; both are required";
        return;
    }
    // Interest, not trust: a binding naming a host nothing remembers would resolve to nothing.
    rememberDestination(binding.hostUuid);
    hostRepo_.rememberBinding(binding);
    qCInfo(lcMoon) << "standing binding" << binding.slotId << "->" << binding.hostUuid << "type"
                   << binding.controllerType;
}

void MoonlightManager::forgetBinding(const QString& slotId) {
    if (!hostRepo_.binding(slotId)) { return; }
    hostRepo_.forgetBinding(slotId);
    qCInfo(lcMoon) << "standing binding" << slotId << "forgotten";
}

QString MoonlightManager::boundHostFor(const QString& slotId) const {
    return bindings_.value(slotId);
}

QStringList MoonlightManager::boundSlots(const QString& uuid) const {
    QStringList out;
    for (auto it = bindings_.constBegin(); it != bindings_.constEnd(); ++it) {
        if (it.value() == uuid) { out.append(it.key()); }
    }
    out.sort();
    return out;
}

int MoonlightManager::controllerCount(const QString& uuid) const {
    if (const auto* session = sessions_.value(uuid, nullptr)) {
        return static_cast<int>(session->controllerCount());
    }
    return static_cast<int>(boundSlots(uuid).size());
}

std::optional<std::uint8_t> MoonlightManager::controllerNumber(const QString& slotId) const {
    const QString uuid = bindings_.value(slotId);
    if (uuid.isEmpty()) { return std::nullopt; }
    if (const auto* session = sessions_.value(uuid, nullptr)) {
        return session->controllerNumber(slotId);
    }
    return std::nullopt;
}

moonlight::SessionUiInputs MoonlightManager::uiInputs(const QString& uuid,
                                                      const QString& slotId) const {
    moonlight::SessionUiInputs in;
    const auto host = hostRepo_.get(uuid);
    in.remembered = host && host->paired();

    if (const auto it = probes_.constFind(uuid); it != probes_.constEnd()) {
        in.probeAttempted = true;
        in.probeInFlight = it->inFlight;
        in.probeAnswered = it->answered;
        in.paired = it->paired;
        in.identityChanged = it->identityChanged;
        in.trustRejected = it->trustRejected;
    }
    in.pairingActive = pairingFlow_->active() && pairingFlow_->hostUuid() == uuid;
    in.pairingRefused = pairingRefusedUuid_ == uuid && !uuid.isEmpty();

    if (const auto it = appCache_.constFind(uuid); it != appCache_.constEnd()) {
        in.appsInFlight = it->inFlight;
        in.appsRead = it->read;
        in.appsFailed = it->failed;
        in.appCount = static_cast<int>(it->apps.size());
        in.pickRemoved = host && pickRemoved(*host);
    }

    if (const auto* session = sessions_.value(uuid, nullptr)) {
        const auto& machine = session->machineState();
        in.sessionLive = machine.phase == moonlight::SessionPhase::Streaming;
        in.bindingLive =
            in.sessionLive && !slotId.isEmpty() && session->controllerNumber(slotId).has_value();
        if (machine.phase == moonlight::SessionPhase::Failed) { in.failure = machine.failure; }
    }
    // Every controller on this host except the one being edited, so a binding
    // that already holds a number is never told the host is full.
    int others = 0;
    for (auto it = bindings_.constBegin(); it != bindings_.constEnd(); ++it) {
        if (it.value() == uuid && it.key() != slotId) { ++others; }
    }
    in.otherControllers = others;
    return in;
}

void MoonlightManager::disconnectHost(const QString& uuid) {
    if (uuid.isEmpty()) { return; }
    cancelPairingWith(uuid);
    if (auto* session = sessions_.value(uuid, nullptr)) {
        const MoonlightLinkState link = session->linkState();
        if (link == MoonlightLinkState::Linking || link == MoonlightLinkState::Live) {
            session->stop(/*handBackApp=*/true);
        }
    }
}

void MoonlightManager::quitHostApp(const QString& uuid) {
    ensureIdentityLoaded();
    const auto host = hostRepo_.get(uuid);
    if (!host || !host->paired()) {
        // /cancel is HTTPS and paired-only, so there is nothing to send.
        qCWarning(lcMoon) << "cancel on" << uuid << "not attempted: host is not paired";
        emit hostAppCancelled(uuid, false);
        return;
    }
    // Our own session first: tearing it down hands the app back through the
    // same /cancel, and leaving it live would race the request. A session at
    // rest holds nothing of ours, whether it never started or failed (the host
    // refused it for somebody else's app, or a live link dropped and was torn
    // down): the bare /cancel is then the whole of the act.
    if (auto* session = sessions_.value(uuid, nullptr)) {
        const bool attemptOfOurs = !moonlight::sessionNeedsStart(session->machineState().phase);
        if (attemptOfOurs) {
            session->stop(/*handBackApp=*/true);
            emit hostAppCancelled(uuid, true);
            probe(uuid);
            return;
        }
    }
    http_->getTls(host->address, host->httpsPort, QStringLiteral("/cancel"), QUrlQuery(),
                  host->serverCertPem,
                  [this, uuid, address = host->address](int status, const QByteArray& body) {
                      const auto refusal = moonxml::parseStatus(body.toStdString());
                      const bool ok = status == 200 && refusal.has_value() && refusal->ok();
                      qCInfo(lcMoon) << "cancel on" << address << "HTTP" << status << "host"
                                     << (refusal ? refusal->code : 0) << "->" << ok;
                      emit hostAppCancelled(uuid, ok);
                      emit rowsChanged();
                      // /cancel answers 200 whether or not anything was
                      // running, so success here proves nothing: ask again.
                      probe(uuid);
                  });
}

// A pairing still walking its phases would finish by upserting the row again, certificate and all:
// the host list would read empty while the pairing anchor stayed on file, and the next pair would
// meet a pin the user believes they deleted. cancel() does not emit finished().
void MoonlightManager::cancelPairingWith(const QString& uuid) {
    if (!pairingFlow_->active() || pairingFlow_->hostUuid() != uuid) { return; }
    qCInfo(lcMoon) << "forget cancels the pairing in flight with" << uuid;
    pairingFlow_->cancel();
}

// The pairing anchor lives IN the row, so removing the row removes the pin.
void MoonlightManager::dropRecordsFor(const QString& uuid) {
    hostRepo_.forgetBindingsForHost(uuid);
    hostRepo_.remove(uuid);
    discovered_.remove(uuid);
    discoveredMisses_.erase(uuid.toStdString());
    probes_.remove(uuid);
    appCache_.remove(uuid);
    if (pairingRefusedUuid_ == uuid) {
        pairingRefusedUuid_.clear();
        pairingRefusedReason_.clear();
    }
    if (activePlayUuid_ == uuid) { activePlayUuid_.clear(); }
}

// The steps run in this order for the reasons each carries, and in no other.
void MoonlightManager::forget(const QString& uuid) {
    if (uuid.isEmpty()) {
        qCWarning(lcMoon) << "forget called with no host";
        return;
    }
    // THE EPOCH FIRST. Every request already on the wire for this host captured the old one and
    // will now drop its own reply, which is what stops a probe or an applist landing a moment later
    // from re-creating the records the rest of this function removes.
    ++epochs_[uuid];
    cancelPairingWith(uuid);
    const QStringList dropped = boundSlots(uuid);
    for (const auto& slotId : dropped) { bindings_.remove(slotId); }
    auto* session = sessions_.take(uuid);

    // EVERY RECORD GOES BEFORE THE SESSION IS MADE TO SPEAK. stop() dispatches through the session
    // machine and raises linkStateChanged, which reaches rowsChanged and every surface bound to it
    // while this function would otherwise still be half done: a handler on the far side of that
    // emit would resolve a host that is on its way out, and a probe asked for there would re-insert
    // probes_[uuid] under the epoch this call already bumped, so its own reply would match and
    // write the record back. The session can be torn down after, because it carries its own COPY of
    // the host record: the /cancel its teardown sends does not read the store.
    dropRecordsFor(uuid);
    if (session != nullptr) {
        session->stop(/*handBackApp=*/true);
        session->deleteLater();
    }
    qCInfo(lcMoon) << "forgot" << uuid << "and the" << dropped.size() << "bindings it carried";
    emit rowsChanged();
}

void MoonlightManager::setLastApp(const QString& uuid, const QString& appId,
                                  const QString& appName) {
    auto host = hostRepo_.get(uuid);
    if (!host) {
        // Only a REMEMBERED host has somewhere to keep a pick. Dropping it
        // quietly is how an app choice silently fails to stick, so it is said
        // out loud instead.
        qCWarning(lcMoon) << "app pick" << appId << "not stored: no remembered host" << uuid;
        return;
    }
    host->lastAppId = appId;
    host->lastAppName = appName;
    hostRepo_.upsert(*host);
    qCInfo(lcMoon) << "host" << uuid << "will next run" << appId;
    emit rowsChanged();
}

void MoonlightManager::setControllerType(const QString& uuid, int type) {
    auto host = hostRepo_.get(uuid);
    if (!host) {
        qCWarning(lcMoon) << "controller type" << type << "not stored: no remembered host" << uuid;
        return;
    }
    host->controllerType = moonlight::migrateControllerType(type);
    hostRepo_.upsert(*host);
    emit rowsChanged();
}

QString MoonlightManager::validateHostAddressUpdate(const QString& uuid, const QString& address,
                                                    int httpPort) const {
    const auto host = hostRepo_.get(uuid);
    if (!host.has_value()) { return util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved); }
    const QString trimmedAddress = address.trimmed();
    if (trimmedAddress.isEmpty()) {
        return util::localizedCopy(util::CopyKey::EnterAddressOrHostname);
    }
    const int effectivePort = httpPort > 0 ? httpPort : 47989;

    for (const auto& existing : hostRepo_.all()) {
        if (existing.uuid != uuid &&
            existing.address.compare(trimmedAddress, Qt::CaseInsensitive) == 0 &&
            existing.httpPort == effectivePort) {
            return util::localizedCopy(util::CopyKey::DuplicateSavedAddress);
        }
    }
    return {};
}

QString MoonlightManager::updateHostAddress(const QString& uuid, const QString& address,
                                            int httpPort, const QString& name) {
    if (const QString err = validateHostAddressUpdate(uuid, address, httpPort); !err.isEmpty()) {
        return err;
    }
    auto host = hostRepo_.get(uuid);
    if (!host.has_value()) { return util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved); }
    const QString trimmedAddress = address.trimmed();
    const int effectivePort = httpPort > 0 ? httpPort : 47989;
    const QString trimmedName = name.trimmed();

    ++epochs_[uuid];
    cancelPairingWith(uuid);
    if (auto* session = sessions_.take(uuid)) {
        session->stop(/*handBackApp=*/false);
        session->deleteLater();
    }
    probes_.remove(uuid);
    appCache_.remove(uuid);

    const bool portChanged = effectivePort != host->httpPort;
    host->address = trimmedAddress;
    host->httpPort = effectivePort;
    if (portChanged) {
        // Sunshine/Moonlight shifts HTTPS by -5 from HTTP (47989 -> 47984); the
        // follow-up /serverinfo probe also adopts any explicit <HttpsPort> the host advertises.
        host->httpsPort = (effectivePort == 47989) ? 47984 : std::max(1, effectivePort - 5);
    }
    if (!trimmedName.isEmpty()) { host->name = trimmedName; }
    hostRepo_.put(uuid, *host);

    if (auto it = discovered_.find(uuid); it != discovered_.end()) {
        it->address = host->address;
        it->httpPort = host->httpPort;
        it->name = host->name;
    }
    emit rowsChanged();
    probe(uuid);
    return {};
}

MoonlightSession* MoonlightManager::session(const QString& uuid) const {
    return sessions_.value(uuid, nullptr);
}

void MoonlightManager::setMotionSwitch(MotionSwitch motionSwitch) {
    motionSwitch_ = std::move(motionSwitch);
}

void MoonlightManager::setTouchpadPick(TouchpadPick touchpadPick) {
    touchpadPick_ = std::move(touchpadPick);
}

std::optional<std::string> MoonlightManager::touchpadPickFor(const QString& uuid) const {
    if (!touchpadPick_) { return std::nullopt; }
    return touchpadPick_(uuid);
}

// The type is the one the session declares for the pad, resolved the same way.
void MoonlightManager::readTouchpadPick(MoonlightSession& session, std::uint8_t number,
                                        const QString& uuid, int storedType,
                                        const moonlight::SourceCapabilities& source) {
    const std::uint8_t type = moonlight::resolveControllerType(storedType, source.motion);
    session.setTouchReaches(
        number, moonlight::touchReachesHost(touchpadPickFor(uuid), source.touchpad, type));
}

void MoonlightManager::refreshMotionSwitches() {
    for (auto it = bindings_.constBegin(); it != bindings_.constEnd(); ++it) {
        readMotionSwitch(it.key());
    }
}

bool MoonlightManager::motionSwitchAllows(const QString& slotId) const {
    return !motionSwitch_ || motionSwitch_(slotId);
}

void MoonlightManager::readMotionSwitch(const QString& slotId) {
    auto* session = sessions_.value(bindings_.value(slotId), nullptr);
    if (session == nullptr) { return; }
    if (const auto number = session->controllerNumber(slotId)) {
        session->setMotionAllowed(*number, motionSwitchAllows(slotId));
    }
}

} // namespace dish::source::moon
