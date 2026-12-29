// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionsViewModel.h"

#include "Network/WifiConnectionManager.h"
#include "core/reducer/ConnectionRows.h"
#include "qml/PlayViewMaps.h"
#include "source/connection/ParallelHostProbe.h"
#include "source/moonlight/MoonlightManager.h"

#include <QPointer>

#include <utility>

namespace dish::qml {

ConnectionsViewModel::ConnectionsViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)), connectionModel_(this) {
    if (deps_.coordinator != nullptr) {
        QObject::connect(deps_.coordinator, &composer::ConnectionCoordinator::connectionsChanged,
                         this, &ConnectionsViewModel::onConnectionsChanged);
    }
    if (deps_.wifi != nullptr) {
        QObject::connect(deps_.wifi, &net::WifiConnectionManager::discoveredChanged, this,
                         &ConnectionsViewModel::discoveredChanged);
        QObject::connect(deps_.wifi, &net::WifiConnectionManager::scanningChanged, this, [this] {
            if (deps_.onSummaryInputsChanged) { deps_.onSummaryInputsChanged(); }
            Q_EMIT scanningChanged();
        });
        QObject::connect(deps_.wifi, &net::WifiConnectionManager::reversePairingChanged, this,
                         &ConnectionsViewModel::reversePairingChanged);
    }
    if (deps_.moonlight != nullptr) {
        QObject::connect(deps_.moonlight, &source::moon::MoonlightManager::rowsChanged, this,
                         [this] {
                             refreshReadyPcCounts();
                             Q_EMIT moonlightChanged();
                         });
        QObject::connect(deps_.moonlight, &source::moon::MoonlightManager::scanningChanged, this,
                         [this] {
                             if (deps_.onSummaryInputsChanged) { deps_.onSummaryInputsChanged(); }
                             Q_EMIT moonlightScanningChanged();
                         });
        QObject::connect(deps_.moonlight, &source::moon::MoonlightManager::pairingChanged, this,
                         &ConnectionsViewModel::moonlightChanged);
        QObject::connect(
            deps_.moonlight, &source::moon::MoonlightManager::pairingFinished, this,
            [this](const QString&, bool, const QString&) { Q_EMIT moonlightChanged(); });
        QObject::connect(deps_.moonlight, &source::moon::MoonlightManager::probeFinished, this,
                         [this](const QString&) { Q_EMIT moonlightChanged(); });
        QObject::connect(deps_.moonlight, &source::moon::MoonlightManager::appsChanged, this,
                         [this](const QString& uuid) {
                             Q_EMIT moonlightAppsChanged(uuid);
                             Q_EMIT moonlightChanged();
                         });
    }
}

bool ConnectionsViewModel::hasPersistedPairing(const QString& id) const {
    if (testMode_) { return connectionRowIds_.contains(id); }
    return deps_.wifi != nullptr && deps_.wifi->hasPersistedPairing(id);
}

std::vector<composer::ConnectionRow> ConnectionsViewModel::currentConnectionRows() const {
    if (testMode_) { return testRows_; }
    return deps_.coordinator != nullptr ? deps_.coordinator->connections().value()
                                        : std::vector<composer::ConnectionRow>{};
}

void ConnectionsViewModel::applyStateTally(
    const ConnectionTally& tally, const std::optional<models::DiscoveredServer>& pairingTarget) {
    onlineCount_ = tally.live;
    connectionCount_ = tally.total;
    firstOnlineName_ = tally.firstLabel;
    pairingActive_ = pairingTarget.has_value();
    pairingServerName_ = pairingActive_ ? pairingTarget->name : QString();
    pairingServerId_ = pairingActive_ ? pairingTarget->id() : QString();
    if (tally.live > lastOnlineCount_) { Q_EMIT pairingSucceeded(); }
    lastOnlineCount_ = tally.live;
    refreshReadyPcCounts();
    Q_EMIT stateChanged();
}

void ConnectionsViewModel::onConnectionsChanged() {
    const auto rows = currentConnectionRows();
    const bool hostsMoved = connectionModel_.setRows(rows);
    if (deps_.onConnectionRowsChanged) { deps_.onConnectionRowsChanged(rows); }

    QSet<QString> ids;
    ids.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        const QString id = QString::fromStdString(row.id);
        if (hasPersistedPairing(id)) { ids.insert(id); }
    }
    if (ids != connectionRowIds_) {
        connectionRowIds_ = std::move(ids);
        Q_EMIT discoveredChanged();
    }
    if (hostsMoved && deps_.onDiagnosticsHostsChanged) { deps_.onDiagnosticsHostsChanged(); }
    refreshReadyPcCounts();
}

void ConnectionsViewModel::notifyDiscoveryActiveChanged() {
    if (deps_.onSummaryInputsChanged) { deps_.onSummaryInputsChanged(); }
    Q_EMIT discoveryActiveChanged();
}

void ConnectionsViewModel::notifyPairingFailed(const QString& serverId,
                                               const QString& reasonToken) {
    Q_EMIT pairingFailed(serverId, reasonToken);
}

void ConnectionsViewModel::refreshReadyPcCounts() {
    const QList<source::moon::MoonlightRow> moonRows =
        deps_.moonlight != nullptr ? deps_.moonlight->rows() : QList<source::moon::MoonlightRow>{};
    const ReadyPcSummary summary = summarizeReadyPcs(
        currentConnectionRows(), [this](const QString& id) { return hasPersistedPairing(id); },
        moonRows);
    if (summary.count == readyPcCount_ && summary.firstName == firstReadyPcName_) { return; }
    readyPcCount_ = summary.count;
    firstReadyPcName_ = summary.firstName;
    Q_EMIT readyPcsChanged();
}

int ConnectionsViewModel::foundCount() const {
    return static_cast<int>(discoveredServers().size());
}

QVariantList ConnectionsViewModel::discoveredServers() const {
    if (testMode_) { return testDiscovered_; }
    if (deps_.wifi == nullptr) { return {}; }
    return projectDiscoveredServers(currentConnectionRows(), deps_.wifi->discoveredServers(),
                                    [this](const QString& id) { return hasPersistedPairing(id); });
}

bool ConnectionsViewModel::isScanning() const {
    return deps_.wifi != nullptr && deps_.wifi->isScanning();
}

bool ConnectionsViewModel::discoveryActive() const {
    return deps_.isDiscoveryActive && deps_.isDiscoveryActive();
}

QVariantList ConnectionsViewModel::moonlightHosts() const {
    if (deps_.moonlight == nullptr) { return {}; }
    const QList<models::DiscoveredServer> satDisc =
        deps_.wifi != nullptr ? deps_.wifi->discoveredServers() : QList<models::DiscoveredServer>{};
    return projectMoonlightHosts(currentConnectionRows(), satDisc, deps_.moonlight->rows(),
                                 [this](const QString& id) { return hasPersistedPairing(id); });
}

bool ConnectionsViewModel::moonlightScanning() const {
    return deps_.moonlight != nullptr && deps_.moonlight->isScanning();
}

QVariantMap ConnectionsViewModel::moonlightPairing() const {
    return projectMoonlightPairing(deps_.moonlight);
}

QVariantMap ConnectionsViewModel::reversePairing() const {
    if (testMode_ && !testReversePairing_.isEmpty()) { return testReversePairing_; }
    return projectReversePairing(deps_.wifi);
}

void ConnectionsViewModel::startDiscovery() {
    if (deps_.wifi != nullptr) { deps_.wifi->startDiscovery(); }
}

void ConnectionsViewModel::connectByServerId(const QString& serverId) {
    if (deps_.wifi == nullptr) { return; }
    for (const auto& s : deps_.wifi->discoveredServers()) {
        if (s.id() == serverId) {
            deps_.wifi->connectTo(s);
            return;
        }
    }
}

bool ConnectionsViewModel::isPairingInFlight(const QString& serverId) const {
    return deps_.wifi != nullptr && deps_.wifi->isPairingInFlight(serverId);
}

void ConnectionsViewModel::setDiscoverySurfaceActive(bool active) {
    if (deps_.setDiscoverySurfaceActive) { deps_.setDiscoverySurfaceActive(active); }
}

void ConnectionsViewModel::rescanAll() {
    if (deps_.rescanAll) { deps_.rescanAll(); }
}

void ConnectionsViewModel::forgetConnection(const QString& connectionId) {
    if (deps_.forgetRememberedTypes) { deps_.forgetRememberedTypes(connectionId); }
    if (deps_.coordinator != nullptr) { deps_.coordinator->forgetConnection(connectionId); }
}

void ConnectionsViewModel::reconnectConnection(const QString& connectionId) {
    if (deps_.coordinator != nullptr) { deps_.coordinator->reconnectConnection(connectionId); }
}

void ConnectionsViewModel::disconnectConnection(const QString& connectionId) {
    if (deps_.moonlight != nullptr && deps_.moonlight->knows(connectionId)) {
        deps_.moonlight->disconnectHost(connectionId);
        return;
    }
    if (deps_.coordinator != nullptr) { deps_.coordinator->disconnectConnection(connectionId); }
}

void ConnectionsViewModel::cancelCustomConnection() {
    ++customConnectionGen_;
    if (deps_.wifi != nullptr) { deps_.wifi->cancelCustomAddress(); }
    if (deps_.moonlight != nullptr) { deps_.moonlight->cancelCustomProbe(); }
    if (customConnectionBusy_ || !customConnectionError_.isEmpty()) {
        customConnectionBusy_ = false;
        customConnectionError_.clear();
        Q_EMIT customConnectionStateChanged();
    }
}

void ConnectionsViewModel::clearCustomConnectionState() {
    if (!customConnectionBusy_ && !customConnectionError_.isEmpty()) {
        customConnectionError_.clear();
        Q_EMIT customConnectionStateChanged();
    }
}

bool ConnectionsViewModel::addCustomConnection(const QString& rawAddress, const QString& transport,
                                               const QString& name, int udpPort) {
    const ParsedAddressAction req =
        parseCustomAddressAction(rawAddress, transport, udpPort, /*emptyHasMessage=*/false);
    if (!req.ok) {
        customConnectionBusy_ = false;
        customConnectionError_ = req.errorText;
        Q_EMIT customConnectionStateChanged();
        return false;
    }

    const std::uint64_t gen = ++customConnectionGen_;
    customConnectionBusy_ = true;
    customConnectionError_.clear();
    Q_EMIT customConnectionStateChanged();

    if (req.transport == net::CustomTransport::Moonlight && deps_.moonlight != nullptr) {
        deps_.moonlight->probeAndAddManualHost(
            req.host, name.trimmed(), req.httpPort, 47984,
            [self = QPointer<ConnectionsViewModel>(this), gen, host = req.host,
             httpPort = req.httpPort](bool ok, reducer::TransportFailure failure, int httpStatus) {
                auto* const s = self.data();
                if (s == nullptr || gen != s->customConnectionGen_) { return; }
                s->customConnectionBusy_ = false;
                s->customConnectionError_ =
                    ok ? QString() : moonlightCustomErrorText(host, httpPort, failure, httpStatus);
                Q_EMIT s->customConnectionStateChanged();
                if (ok) { Q_EMIT s->customConnectionSucceeded(QStringLiteral("moonlight"), false); }
            });
        return true;
    }

    if (deps_.wifi == nullptr) {
        customConnectionBusy_ = false;
        Q_EMIT customConnectionStateChanged();
        return false;
    }
    deps_.wifi->connectCustomAddress(
        req.host, req.httpPort, req.udpPort,
        [self = QPointer<ConnectionsViewModel>(this),
         gen](const net::WifiConnectionManager::CustomConnectResult& res) {
            auto* const s = self.data();
            if (s == nullptr || gen != s->customConnectionGen_) { return; }
            s->customConnectionBusy_ = false;
            s->customConnectionError_ = res.ok ? QString() : res.errorMessage;
            Q_EMIT s->customConnectionStateChanged();
            if (res.ok) {
                Q_EMIT s->customConnectionSucceeded(QStringLiteral("satellite"),
                                                    res.pairingStarted);
            }
        },
        name.trimmed());
    return true;
}

void ConnectionsViewModel::cancelEditConnectionAddress() {
    ++editAddressGen_;
    if (deps_.wifi != nullptr) { deps_.wifi->cancelUpdateConnectionAddress(); }
    if (editAddressBusy_ || !editAddressError_.isEmpty()) {
        editAddressBusy_ = false;
        editAddressError_.clear();
        Q_EMIT editAddressStateChanged();
    }
}

void ConnectionsViewModel::clearEditConnectionAddressState() {
    if (!editAddressBusy_ && !editAddressError_.isEmpty()) {
        editAddressError_.clear();
        Q_EMIT editAddressStateChanged();
    }
}

bool ConnectionsViewModel::editConnectionAddress(const QString& connectionId,
                                                 const QString& rawAddress, int udpPort,
                                                 const QString& name) {
    if (connectionId.isEmpty()) { return false; }
    const bool isMoonlight = deps_.moonlight != nullptr && deps_.moonlight->knows(connectionId);
    const ParsedAddressAction req = parseCustomAddressAction(
        rawAddress, isMoonlight ? QStringLiteral("moonlight") : QStringLiteral("satellite"),
        udpPort, /*emptyHasMessage=*/true);
    if (!req.ok) {
        editAddressBusy_ = false;
        editAddressError_ = req.errorText;
        Q_EMIT editAddressStateChanged();
        return false;
    }

    if (isMoonlight) {
        const QString err = deps_.updateMoonlightHostAddress
                                ? deps_.updateMoonlightHostAddress(connectionId, req.host,
                                                                   req.httpPort, name.trimmed())
                                : QString();
        editAddressBusy_ = false;
        editAddressError_ = err;
        Q_EMIT editAddressStateChanged();
        if (err.isEmpty()) {
            Q_EMIT editAddressSucceeded(connectionId, connectionId);
            return true;
        }
        return false;
    }

    if (deps_.wifi == nullptr) { return false; }
    const std::uint64_t gen = ++editAddressGen_;
    editAddressBusy_ = true;
    editAddressError_.clear();
    Q_EMIT editAddressStateChanged();

    deps_.wifi->updateConnectionAddress(
        connectionId, req.host, req.httpPort, req.udpPort, name.trimmed(),
        [self = QPointer<ConnectionsViewModel>(this), gen,
         connectionId](const net::WifiConnectionManager::EditAddressResult& res) {
            auto* const s = self.data();
            if (s == nullptr || gen != s->editAddressGen_) { return; }
            s->editAddressBusy_ = false;
            s->editAddressError_ = res.ok ? QString() : res.errorMessage;
            Q_EMIT s->editAddressStateChanged();
            if (res.ok) { Q_EMIT s->editAddressSucceeded(connectionId, res.newId); }
        });
    return true;
}

void ConnectionsViewModel::probeAndConnectAddress(const QString& rawAddress,
                                                  const QString& protocolHint, int customPort,
                                                  const QString& name) {
    const QString trimmed = rawAddress.trimmed();
    if (trimmed.isEmpty()) {
        customConnectionError_ = tr("Enter an IP address or hostname.");
        Q_EMIT customConnectionStateChanged();
        return;
    }
    if (protocolHint == QLatin1String("satellite") || protocolHint == QLatin1String("moonlight") ||
        protocolHint == QLatin1String("punktfunk")) {
        const bool sat = protocolHint == QLatin1String("satellite");
        const QString addr =
            customPort > 0 ? QStringLiteral("%1:%2").arg(trimmed).arg(customPort) : trimmed;
        addCustomConnection(addr, sat ? QStringLiteral("satellite") : QStringLiteral("moonlight"),
                            name, sat ? models::kDefaultUdpPort : 0);
        return;
    }
    if (deps_.parallelProbe == nullptr) {
        addCustomConnection(trimmed, QStringLiteral("auto"), name, models::kDefaultUdpPort);
        return;
    }

    customConnectionBusy_ = true;
    customConnectionError_.clear();
    Q_EMIT customConnectionStateChanged();

    deps_.parallelProbe->start(
        trimmed, protocolHint, customPort,
        [self = QPointer<ConnectionsViewModel>(this), trimmed,
         name](const source::connection::ParallelProbeResult& res) {
            auto* const s = self.data();
            if (s == nullptr) { return; }
            s->customConnectionBusy_ = false;
            const auto best = res.bestMatch();
            if (!best.has_value()) {
                s->customConnectionError_ = tr("No PC answered at %1. Check that Satellite, "
                                               "Sunshine, or Apollo is running.")
                                                .arg(trimmed);
                Q_EMIT s->customConnectionStateChanged();
                return;
            }
            Q_EMIT s->customConnectionStateChanged();
            const ProbeMatchTarget target =
                targetForProbeMatch(best->protocol, best->host, best->port, best->name, name);
            s->addCustomConnection(target.address, target.transport, target.label, target.udpPort);
        });
}

QVariantMap ConnectionsViewModel::connectionDetail(const QString& connectionId) const {
    if (testMode_) {
        const std::string targetId = connectionId.toStdString();
        for (const auto& r : testRows_) {
            if (r.id == targetId) {
                return projectConnectionDetail(connectionId, r, nullptr, nullptr,
                                               deps_.hostBoundSlotCount);
            }
        }
        return projectTestDiscoveredDetail(connectionId, testDiscovered_);
    }
    const auto summary = deps_.coordinator != nullptr
                             ? deps_.coordinator->summary(connectionId.toStdString())
                             : std::nullopt;
    return projectConnectionDetail(connectionId, summary, deps_.wifi, deps_.moonlight,
                                   deps_.hostBoundSlotCount);
}

QVariantList ConnectionsViewModel::savedConnectionCards(bool availableOnly) const {
    const QList<source::moon::MoonlightRow> moonRows =
        deps_.moonlight != nullptr ? deps_.moonlight->rows() : QList<source::moon::MoonlightRow>{};
    return projectSavedConnectionCards(
        connectionModel_, [this](const QString& id) { return hasPersistedPairing(id); }, moonRows,
        deps_.hostBoundSlotCount, availableOnly);
}

QVariantList ConnectionsViewModel::liveSessionEntries() const {
    const QList<source::moon::MoonlightRow> moonRows =
        deps_.moonlight != nullptr ? deps_.moonlight->rows() : QList<source::moon::MoonlightRow>{};
    return projectLiveSessionEntries(currentConnectionRows(), moonRows, deps_.hostBoundSlotCount);
}

void ConnectionsViewModel::reconnectAllDisconnected() {
    for (const auto& r : currentConnectionRows()) {
        if (!reducer::isLiveLink(r.live) && r.live != reducer::UiLinkState::Connecting &&
            r.live != reducer::UiLinkState::Found) {
            reconnectConnection(QString::fromStdString(r.id));
        }
    }
}

void ConnectionsViewModel::pairByServerId(const QString& serverId, const QString& pin) {
    if (testMode_) {
        if (pin == QLatin1String("0000")) {
            Q_EMIT pairingFailed(serverId, QStringLiteral("wrongPin"));
        }
        return;
    }
    if (deps_.wifi == nullptr) { return; }
    if (const auto s = deps_.wifi->resolveKnownServer(serverId)) {
        deps_.wifi->pairWithPin(*s, pin);
    }
}

void ConnectionsViewModel::clearPairingTarget() {
    if (deps_.clearPairingTarget) { deps_.clearPairingTarget(); }
}

void ConnectionsViewModel::requestReversePairing(const QString& serverId) {
    if (testMode_) {
        static constexpr const char* kTestPins[] = {"4281", "7392", "5164", "8407"};
        testReversePairing_ = makeTestReverseAwaitingState(serverId, testDiscovered_);
        testReversePairing_[QStringLiteral("pin")] =
            QString::fromLatin1(kTestPins[testPinCounter_++ % 4U]);
        Q_EMIT reversePairingChanged();
        return;
    }
    if (deps_.wifi == nullptr) { return; }
    if (const auto s = deps_.wifi->resolveKnownServer(serverId)) {
        deps_.wifi->requestReversePairing(*s);
    }
}

void ConnectionsViewModel::cancelReversePairing() {
    if (testMode_) {
        testReversePairing_[QStringLiteral("phase")] = QStringLiteral("idle");
        Q_EMIT reversePairingChanged();
    } else if (deps_.wifi != nullptr) {
        deps_.wifi->cancelReversePairing();
    }
}

void ConnectionsViewModel::abandonPairing(const QString& serverId) {
    if (testMode_) {
        testReversePairing_[QStringLiteral("phase")] = QStringLiteral("idle");
        Q_EMIT reversePairingChanged();
    } else if (deps_.wifi != nullptr) {
        deps_.wifi->abandonPairing(serverId);
    }
}

void ConnectionsViewModel::pairMoonlight(const QString& uuid) {
    if (deps_.moonlight != nullptr) { deps_.moonlight->pair(uuid); }
}

void ConnectionsViewModel::cancelMoonlightPairing() {
    if (deps_.moonlight != nullptr) { deps_.moonlight->cancelPairing(); }
}

void ConnectionsViewModel::forgetMoonlight(const QString& uuid) {
    if (deps_.forgetMoonlightHost) { deps_.forgetMoonlightHost(uuid); }
}

void ConnectionsViewModel::probeMoonlightHost(const QString& uuid) {
    if (deps_.moonlight != nullptr) { deps_.moonlight->probe(uuid); }
}

void ConnectionsViewModel::refreshMoonlightApps(const QString& uuid) {
    if (deps_.moonlight != nullptr) { deps_.moonlight->refreshApps(uuid); }
}

QVariantList ConnectionsViewModel::moonlightApps(const QString& uuid) const {
    return projectMoonlightApps(deps_.moonlight, uuid);
}

void ConnectionsViewModel::setMoonlightApp(const QString& uuid, const QString& appId,
                                           const QString& appName) {
    if (deps_.moonlight != nullptr) { deps_.moonlight->setLastApp(uuid, appId, appName); }
}

void ConnectionsViewModel::quitMoonlightApp(const QString& uuid) {
    if (deps_.moonlight != nullptr) { deps_.moonlight->quitHostApp(uuid); }
}

QVariantMap ConnectionsViewModel::moonlightSession(const QString& uuid,
                                                   const QString& slotId) const {
    return projectMoonlightSession(deps_.moonlight, uuid, slotId);
}

void ConnectionsViewModel::openMoonlightWebUi(const QString& address) {
    const QString trimmed = address.trimmed();
    if (trimmed.isEmpty() || !deps_.openExternalUrl) { return; }
    deps_.openExternalUrl(QStringLiteral("https://%1:47990").arg(trimmed));
}

QString ConnectionsViewModel::moonlightVendorLabel(const QString& uuid) const {
    if (deps_.moonlight != nullptr) {
        if (const auto row = deps_.moonlight->row(uuid)) {
            return moonlightVendorDisplayLabel(row->vendor);
        }
    }
    return tr("Moonlight host");
}

bool ConnectionsViewModel::wakePc(const QString& connectionId, const QString& andPlayAppId) {
    return deps_.power != nullptr && deps_.power->wakePc(connectionId, andPlayAppId);
}

bool ConnectionsViewModel::putPcToSleep(const QString& connectionId) {
    return deps_.power != nullptr && deps_.power->putPcToSleep(connectionId);
}

bool ConnectionsViewModel::canWakePc(const QString& connectionId) const {
    return deps_.power != nullptr && deps_.power->canWakePc(connectionId);
}

bool ConnectionsViewModel::isWakingPc(const QString& connectionId) const {
    return deps_.power != nullptr && deps_.power->isWakingPc(connectionId);
}

void ConnectionsViewModel::testAddPairedPc(const QString& id, const QString& label,
                                           const QString& ip) {
    testMode_ = true;
    testRows_.push_back(makeTestPairedConnectionRow(id, label, ip));
    connectionCount_ = onlineCount_ = static_cast<int>(testRows_.size());
    connectionRowIds_.insert(id);
    testDiscovered_.removeIf([&id](const QVariant& item) {
        return item.toMap().value(QStringLiteral("id")).toString() == id;
    });
    onConnectionsChanged();
    Q_EMIT discoveredChanged();
    Q_EMIT stateChanged();
}

void ConnectionsViewModel::testAddDiscoveredPc(const QString& id, const QString& name,
                                               const QString& ip) {
    testMode_ = true;
    testDiscovered_.append(makeTestDiscoveredEntry(id, name, ip));
    Q_EMIT discoveredChanged();
}

void ConnectionsViewModel::testSetReversePairing(const QVariantMap& state) {
    testMode_ = true;
    testReversePairing_ = state;
    Q_EMIT reversePairingChanged();
}

void ConnectionsViewModel::clearTestOverrides() {
    testMode_ = false;
    testPinCounter_ = 0;
    connectionCount_ = onlineCount_ = 0;
    testRows_.clear();
    testDiscovered_.clear();
    testReversePairing_.clear();
    connectionRowIds_.clear();
    connectionModel_.setRows({});
    Q_EMIT discoveredChanged();
    Q_EMIT reversePairingChanged();
    Q_EMIT stateChanged();
}

} // namespace dish::qml
