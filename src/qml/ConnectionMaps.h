// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariant projections and localized validation messages for
// Satellite & Moonlight connections, discovered servers, live sessions, and
// PC detail cards.

#pragma once

#include "Models/Models.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/HostDedup.h"
#include "core/reducer/RestOutcome.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/net/HostAddressParser.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

namespace dish::composer {
class PowerLifecycleBridge;
} // namespace dish::composer

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::qml {

class ConnectionListModel;

constexpr int kDefaultSatelliteSlotCapacity = 16;
constexpr int kMoonlightSlotCapacity = 4;

struct ConnectionTally {
    int live = 0;
    int total = 0;
    QString firstLabel;
};

ConnectionTally tallyConnections(const QList<models::ConnectionSummary>& conns);

QString moonlightLinkToken(source::moon::MoonlightLinkState link);
QString moonlightCustomErrorText(const QString& host, int httpPort,
                                 reducer::TransportFailure failure, int httpStatus);
QString customAddressErrorText(net::CustomAddressError error, bool emptyHasMessage);

QVariantList projectMoonlightHosts(const std::vector<composer::ConnectionRow>& satRows,
                                   const QList<models::DiscoveredServer>& satDiscovered,
                                   const QList<source::moon::MoonlightRow>& moonRows);

QVariantList projectDiscoveredServers(
    const QList<models::DiscoveredServer>& discovered, const QSet<QString>& pairedRowIds,
    const std::vector<composer::ConnectionRow>& rememberedUnpaired = {},
    const QSet<QString>& pairingIds = {}, const QSet<QString>& rememberedIds = {});

struct PartitionedSatelliteRows {
    std::vector<composer::ConnectionRow> paired;
    std::vector<composer::ConnectionRow> unpaired;
    QSet<QString> pairedIds;
};

PartitionedSatelliteRows partitionSatelliteRows(const std::vector<composer::ConnectionRow>& rows);

QVariantList projectDiscoveredServersFor(const std::vector<composer::ConnectionRow>& allRows,
                                         const net::WifiConnectionManager* wifi);

QVariantMap projectConnectionDetail(const QString& connectionId,
                                    const std::optional<composer::ConnectionRow>& summary,
                                    const net::WifiConnectionManager* wifi,
                                    const source::moon::MoonlightManager* moonlight,
                                    const std::function<int(const QString&)>& hostBoundSlotCount,
                                    const composer::PowerLifecycleBridge* power = nullptr);

QVariantList
projectLiveSessionEntries(const std::vector<composer::ConnectionRow>& satRows,
                          const QList<source::moon::MoonlightRow>& moonRows,
                          const std::function<int(const QString&)>& hostBoundSlotCount);

QVariantList projectSavedConnectionCards(
    const ConnectionListModel& connectionModel, const QList<source::moon::MoonlightRow>& moonRows,
    const std::function<int(const QString&)>& hostBoundSlotCount, bool availableOnly,
    const composer::PowerLifecycleBridge* power = nullptr);

QVariantList projectMoonlightApps(const source::moon::MoonlightManager* moonlight,
                                  const QString& uuid);

QVariantMap projectMoonlightSession(const source::moon::MoonlightManager* moonlight,
                                    const QString& uuid, const QString& slotId);

QVariantMap projectTestDiscoveredDetail(const QString& connectionId,
                                        const QVariantList& discovered);

struct ReadyPcSummary {
    int count = 0;
    QString firstName;
};

ReadyPcSummary summarizeReadyPcs(const std::vector<composer::ConnectionRow>& satRows,
                                 const QList<source::moon::MoonlightRow>& moonRows);

QVariantMap projectMoonlightPairing(const source::moon::MoonlightManager* moonlight);
QVariantMap projectReversePairing(const net::WifiConnectionManager* wifi);

struct ParsedAddressAction {
    bool ok = false;
    QString errorText;
    net::CustomTransport transport = net::CustomTransport::Auto;
    QString host;
    int httpPort = 0;
    int udpPort = 0;
};

ParsedAddressAction parseCustomAddressAction(const QString& rawAddress, const QString& transport,
                                             int udpPort, bool emptyHasMessage);

composer::ConnectionRow makeTestPairedConnectionRow(const QString& id, const QString& label,
                                                    const QString& ip);
QVariantMap makeTestDiscoveredEntry(const QString& id, const QString& name, const QString& ip);
QVariantMap makeTestReverseAwaitingState(const QString& serverId, const QVariantList& discovered);

struct ProbeMatchTarget {
    QString address;
    QString transport;
    QString label;
    int udpPort = 0;
};

ProbeMatchTarget targetForProbeMatch(reducer::HostProtocol protocol, const QString& host, int port,
                                     const QString& detectedName, const QString& explicitName);

} // namespace dish::qml
