// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for Satellite & Moonlight connections, discovery,
// pairing (PIN + reverse pairing), custom/edit address probing, and wake/sleep,
// exposed at `App.connections`.

#pragma once

#include "Models/Models.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/ConnectionsComposer.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/reducer/ReversePairing.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionMaps.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::connection {
class ParallelHostProbe;
} // namespace dish::source::connection

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::qml {

class ConnectionsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(int readyPcCount READ readyPcCount NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstReadyPcName READ firstReadyPcName NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(
        bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionStateChanged)
    Q_PROPERTY(QString customConnectionError READ customConnectionError NOTIFY
                   customConnectionStateChanged)
    Q_PROPERTY(bool editAddressBusy READ editAddressBusy NOTIFY editAddressStateChanged)
    Q_PROPERTY(QString editAddressError READ editAddressError NOTIFY editAddressStateChanged)
    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)
    Q_PROPERTY(QVariantList moonlightHosts READ moonlightHosts NOTIFY moonlightChanged)
    Q_PROPERTY(bool moonlightScanning READ moonlightScanning NOTIFY moonlightScanningChanged)
    Q_PROPERTY(QVariantMap moonlightPairing READ moonlightPairing NOTIFY moonlightChanged)
    Q_PROPERTY(QVariantMap reversePairing READ reversePairing NOTIFY reversePairingChanged)

  public:
    struct Deps {
        composer::ConnectionCoordinator* coordinator = nullptr;
        net::WifiConnectionManager* wifi = nullptr;
        source::moon::MoonlightManager* moonlight = nullptr;
        source::connection::ParallelHostProbe* parallelProbe = nullptr;
        composer::PowerLifecycleBridge* power = nullptr;

        std::function<bool()> isDiscoveryActive;
        std::function<void(bool)> setDiscoverySurfaceActive;
        std::function<void()> rescanAll;
        std::function<void(const QString&)> forgetRememberedTypes;
        std::function<void(const QString&)> forgetMoonlightHost;
        std::function<void()> clearPairingTarget;
        std::function<QString(const QString&, const QString&, int, const QString&)>
            updateMoonlightHostAddress;
        std::function<int(const QString&)> hostBoundSlotCount;
        std::function<void(const QString&)> openExternalUrl;
        std::function<void(const std::vector<composer::ConnectionRow>&)> onConnectionRowsChanged;
        std::function<void()> onDiagnosticsHostsChanged;
        std::function<void()> onSummaryInputsChanged;
    };

    explicit ConnectionsViewModel(Deps deps, QObject* parent = nullptr);
    ~ConnectionsViewModel() override = default;

    ConnectionsViewModel(const ConnectionsViewModel&) = delete;
    ConnectionsViewModel& operator=(const ConnectionsViewModel&) = delete;

    ConnectionListModel* connectionModel() noexcept { return &connectionModel_; }
    int onlineCount() const noexcept { return onlineCount_; }
    int connectionCount() const noexcept { return connectionCount_; }
    int readyPcCount() const noexcept { return readyPcCount_; }
    QString firstReadyPcName() const { return firstReadyPcName_; }
    QString firstOnlineName() const { return firstOnlineName_; }
    int foundCount() const;
    QVariantList discoveredServers() const;
    bool isScanning() const;
    bool discoveryActive() const;
    bool customConnectionBusy() const noexcept { return customConnectionBusy_; }
    QString customConnectionError() const { return customConnectionError_; }
    bool editAddressBusy() const noexcept { return editAddressBusy_; }
    QString editAddressError() const { return editAddressError_; }
    bool pairingActive() const noexcept { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }
    int satellitePinDigits() const noexcept { return reducer::kSatellitePinDigits; }
    QVariantList moonlightHosts() const;
    bool moonlightScanning() const;
    QVariantMap moonlightPairing() const;
    QVariantMap reversePairing() const;

    void applyStateTally(const ConnectionTally& tally,
                         const std::optional<models::DiscoveredServer>& pairingTarget);
    void onConnectionsChanged();
    void notifyDiscoveryActiveChanged();
    void notifyPairingFailed(const QString& serverId, const QString& reasonToken);
    void refreshReadyPcCounts();

    void startDiscovery();
    void connectByServerId(const QString& serverId);
    bool isPairingInFlight(const QString& serverId) const;

    // ── Test seam helpers (used by QmlTestAppRoot) ───────────────────────────
    void testAddPairedPc(const QString& id, const QString& label, const QString& ip);
    void testAddDiscoveredPc(const QString& id, const QString& name, const QString& ip);
    void testSetReversePairing(const QVariantMap& state);
    void clearTestOverrides();

    Q_INVOKABLE void setDiscoverySurfaceActive(bool active);
    Q_INVOKABLE void rescanAll();
    Q_INVOKABLE void forgetConnection(const QString& connectionId);
    Q_INVOKABLE void reconnectConnection(const QString& connectionId);
    Q_INVOKABLE void disconnectConnection(const QString& connectionId);
    Q_INVOKABLE bool addCustomConnection(const QString& rawAddress,
                                         const QString& transport = QStringLiteral("auto"),
                                         const QString& name = QString(), int udpPort = 0);
    Q_INVOKABLE void cancelCustomConnection();
    Q_INVOKABLE void clearCustomConnectionState();
    Q_INVOKABLE bool editConnectionAddress(const QString& connectionId, const QString& rawAddress,
                                           int udpPort = 0, const QString& name = QString());
    Q_INVOKABLE void cancelEditConnectionAddress();
    Q_INVOKABLE void clearEditConnectionAddressState();
    Q_INVOKABLE void probeAndConnectAddress(const QString& rawAddress,
                                            const QString& protocolHint = QStringLiteral("auto"),
                                            int customPort = 0, const QString& name = QString());
    Q_INVOKABLE QVariantMap connectionDetail(const QString& connectionId) const;
    Q_INVOKABLE QVariantList savedConnectionCards(bool availableOnly = false) const;
    Q_INVOKABLE QVariantList liveSessionEntries() const;
    Q_INVOKABLE void reconnectAllDisconnected();
    Q_INVOKABLE void pairByServerId(const QString& serverId, const QString& pin);
    Q_INVOKABLE void clearPairingTarget();
    Q_INVOKABLE void requestReversePairing(const QString& serverId);
    Q_INVOKABLE void cancelReversePairing();
    Q_INVOKABLE void abandonPairing(const QString& serverId);
    Q_INVOKABLE void pairMoonlight(const QString& uuid);
    Q_INVOKABLE void cancelMoonlightPairing();
    Q_INVOKABLE void forgetMoonlight(const QString& uuid);
    Q_INVOKABLE void probeMoonlightHost(const QString& uuid);
    Q_INVOKABLE void refreshMoonlightApps(const QString& uuid);
    Q_INVOKABLE QVariantList moonlightApps(const QString& uuid) const;
    Q_INVOKABLE void setMoonlightApp(const QString& uuid, const QString& appId,
                                     const QString& appName);
    Q_INVOKABLE void quitMoonlightApp(const QString& uuid);
    Q_INVOKABLE QVariantMap moonlightSession(const QString& uuid, const QString& slotId) const;
    Q_INVOKABLE void openMoonlightWebUi(const QString& address);
    Q_INVOKABLE QString moonlightVendorLabel(const QString& uuid) const;
    Q_INVOKABLE bool wakePc(const QString& connectionId, const QString& andPlayAppId = QString());
    Q_INVOKABLE bool cancelWakePc(const QString& connectionId);
    Q_INVOKABLE bool putPcToSleep(const QString& connectionId);
    Q_INVOKABLE bool canWakePc(const QString& connectionId) const;
    Q_INVOKABLE bool isWakingPc(const QString& connectionId) const;

  Q_SIGNALS:
    void stateChanged();
    void discoveredChanged();
    void scanningChanged();
    void discoveryActiveChanged();
    void customConnectionStateChanged();
    void customConnectionSucceeded(const QString& transport, bool pairingStarted);
    void editAddressStateChanged();
    void editAddressSucceeded(const QString& oldConnectionId, const QString& newConnectionId);
    void readyPcsChanged();
    void moonlightChanged();
    void moonlightScanningChanged();
    void moonlightAppsChanged(const QString& uuid);
    void reversePairingChanged();
    void pairingSucceeded();
    void pairingFailed(const QString& serverId, const QString& reasonToken);

  private:
    std::vector<composer::ConnectionRow> currentConnectionRows() const;

    Deps deps_;
    ConnectionListModel connectionModel_;
    int onlineCount_ = 0;
    int connectionCount_ = 0;
    int lastOnlineCount_ = 0;
    int readyPcCount_ = 0;
    QString firstReadyPcName_;
    QString firstOnlineName_;
    bool pairingActive_ = false;
    QString pairingServerName_;
    QString pairingServerId_;
    bool customConnectionBusy_ = false;
    QString customConnectionError_;
    std::uint64_t customConnectionGen_ = 0;
    bool editAddressBusy_ = false;
    QString editAddressError_;
    std::uint64_t editAddressGen_ = 0;
    QSet<QString> pairedRowIds_;
    std::vector<composer::ConnectionRow> unpairedRows_;

    // Test-mode overrides (active only in QmlTestAppRoot when wifi == nullptr).
    bool testMode_ = false;
    std::size_t testPinCounter_ = 0;
    std::vector<composer::ConnectionRow> testRows_;
    QVariantList testDiscovered_;
    QVariantMap testReversePairing_;
};

} // namespace dish::qml
