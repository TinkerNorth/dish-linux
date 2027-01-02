// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionMaps.h"

#include "Models/CatalogAdapters.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostDedup.h"
#include "core/reducer/SessionDiagnostics.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionListModel.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/HomeCards.h"
#include "qml/RenderTokens.h"

#include <QCoreApplication>

#include <algorithm>
#include <utility>

namespace dish::qml {

namespace {

reducer::HostProtocol hostProtocolForMoonlightVendor(const QString& vendor) {
    if (vendor == QLatin1String("punktfunk")) { return reducer::HostProtocol::Punktfunk; }
    if (vendor == QLatin1String("apollo")) { return reducer::HostProtocol::Apollo; }
    if (vendor == QLatin1String("vibepollo")) { return reducer::HostProtocol::Vibepollo; }
    if (vendor == QLatin1String("sunshine")) { return reducer::HostProtocol::Sunshine; }
    if (vendor == QLatin1String("wolf")) { return reducer::HostProtocol::Wolf; }
    return reducer::HostProtocol::MoonlightUnknown;
}

// Shared baseline schema for every PC detail page (Moonlight, paired/remembered
// Satellite, and discovered unpaired Satellite) so no PC page can silently omit
// fields like macAddress, canWake, waking, or retrying (WIN-32).
// Keep "trust" empty here so paired Moonlight hosts never inherit "notPaired"
// and break PcDetailPage.qml's paired fallback.
QVariantMap basePcDetail(const QString& connectionId, const QString& kind) {
    return {
        {QStringLiteral("exists"), true},
        {QStringLiteral("connectionId"), connectionId},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("label"), QString()},
        {QStringLiteral("address"), QString()},
        {QStringLiteral("hostname"), QString()},
        {QStringLiteral("httpPort"), 0},
        {QStringLiteral("udpPort"), 0},
        {QStringLiteral("canEditAddress"), false},
        {QStringLiteral("remembered"), false},
        {QStringLiteral("paired"), false},
        {QStringLiteral("trust"), QString()},
        {QStringLiteral("discovered"), false},
        {QStringLiteral("pairing"), false},
        {QStringLiteral("retrying"), false},
        {QStringLiteral("live"), false},
        {QStringLiteral("linkState"), QString()},
        {QStringLiteral("chip"), QString()},
        {QStringLiteral("dotColor"), QStringLiteral("muted")},
        {QStringLiteral("compat"), QStringLiteral("unknown")},
        {QStringLiteral("maxControllers"), 0},
        {QStringLiteral("yourSlots"), 0},
        {QStringLiteral("otherSlots"), 0},
        {QStringLiteral("appName"), QString()},
        {QStringLiteral("appId"), QString()},
        {QStringLiteral("appliedEpoch"), -1},
        {QStringLiteral("hostEpoch"), -1},
        {QStringLiteral("missedAcks"), 0},
        {QStringLiteral("activeControllers"), -1},
        {QStringLiteral("backendAvailable"), -1},
        {QStringLiteral("hostBackend"), QString()},
        {QStringLiteral("latencyOneWayMs"), 0.0},
        {QStringLiteral("mouseControlState"), QStringLiteral("notSupported")},
        {QStringLiteral("pointerRefused"), false},
        {QStringLiteral("sessionFailure"), QString()},
        {QStringLiteral("closeReason"), QString()},
        {QStringLiteral("retryCountdownSec"), 0},
        {QStringLiteral("settledProtocolVersion"), 0},
        {QStringLiteral("serverVersion"), QString()},
        {QStringLiteral("backendId"), QString()},
        {QStringLiteral("hapticAudioAvailable"), false},
        {QStringLiteral("hostMicAvailable"), false},
        {QStringLiteral("hostSpeakerAvailable"), false},
        {QStringLiteral("hostSleepAllowed"), false},
        {QStringLiteral("latencyText"), QString()},
        {QStringLiteral("latencySamples"), 0},
        {QStringLiteral("macAddress"), QString()},
        {QStringLiteral("canWake"), false},
        {QStringLiteral("waking"), false},
        {QStringLiteral("wakeStillWaiting"), false},
        {QStringLiteral("wakeTimedOut"), false},
    };
}

QVariantMap projectMoonlightDetail(const source::moon::MoonlightRow& moon, bool remembered,
                                   int yourSlots, const composer::PowerLifecycleBridge* power) {
    const bool reachable = moon.reachable();
    QVariantMap out = basePcDetail(moon.uuid, QStringLiteral("moonlight"));
    out[QStringLiteral("label")] = moon.name.isEmpty() ? moon.address : moon.name;
    out[QStringLiteral("address")] = moon.address;
    out[QStringLiteral("httpPort")] = moon.httpPort;
    out[QStringLiteral("canEditAddress")] = remembered;
    out[QStringLiteral("remembered")] = remembered;
    out[QStringLiteral("paired")] = moon.paired;
    out[QStringLiteral("discovered")] = reachable;
    out[QStringLiteral("live")] = moon.link == source::moon::MoonlightLinkState::Live;
    const auto link = moon.link;
    out[QStringLiteral("linkState")] =
        link == source::moon::MoonlightLinkState::Live      ? QStringLiteral("connected")
        : link == source::moon::MoonlightLinkState::Linking ? QStringLiteral("connecting")
        : link == source::moon::MoonlightLinkState::Failed  ? QStringLiteral("stale")
        : moon.paired                                       ? QStringLiteral("ready")
                                                            : QStringLiteral("found");
    out[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
    out[QStringLiteral("yourSlots")] = yourSlots;
    out[QStringLiteral("appName")] = moon.lastAppName;
    out[QStringLiteral("appId")] = moon.lastAppId;
    out[QStringLiteral("backendId")] = QStringLiteral("Moonlight");
    out[QStringLiteral("macAddress")] = moon.macAddress;
    out[QStringLiteral("canWake")] = !reachable && !moon.macAddress.isEmpty();
    out[QStringLiteral("waking")] = power != nullptr && power->isWakingPc(moon.uuid);
    out[QStringLiteral("wakeStillWaiting")] =
        power != nullptr && power->isStillWaitingPc(moon.uuid);
    out[QStringLiteral("wakeTimedOut")] = power != nullptr && power->isWakeTimedOutPc(moon.uuid);
    return out;
}

QVariantMap projectFoundSatelliteDetail(const QString& connectionId,
                                        const models::DiscoveredServer& found,
                                        reducer::SatelliteTrust trust, bool pairing,
                                        const QString& macAddress,
                                        const composer::PowerLifecycleBridge* power) {
    QVariantMap out = basePcDetail(connectionId, QStringLiteral("satellite"));
    out[QStringLiteral("label")] =
        found.name.isEmpty() ? (found.ip.isEmpty() ? found.hostname : found.ip) : found.name;
    out[QStringLiteral("address")] = found.ip;
    out[QStringLiteral("hostname")] = found.hostname;
    out[QStringLiteral("httpPort")] = found.httpPort;
    out[QStringLiteral("udpPort")] = found.udpPort;
    out[QStringLiteral("discovered")] = true;
    out[QStringLiteral("paired")] = trust == reducer::SatelliteTrust::Paired;
    out[QStringLiteral("trust")] = tokens::satelliteTrustToken(trust);
    out[QStringLiteral("pairing")] = pairing;
    out[QStringLiteral("linkState")] = QStringLiteral("found");
    out[QStringLiteral("chip")] = QStringLiteral("found");
    out[QStringLiteral("maxControllers")] = 4;
    out[QStringLiteral("macAddress")] = macAddress;
    out[QStringLiteral("canWake")] = power != nullptr && power->canWakePc(connectionId);
    out[QStringLiteral("waking")] = power != nullptr && power->isWakingPc(connectionId);
    out[QStringLiteral("wakeStillWaiting")] =
        power != nullptr && power->isStillWaitingPc(connectionId);
    out[QStringLiteral("wakeTimedOut")] = power != nullptr && power->isWakeTimedOutPc(connectionId);
    return out;
}

} // namespace

ConnectionTally tallyConnections(const QList<models::ConnectionSummary>& conns) {
    ConnectionTally tally;
    for (const auto& c : conns) {
        if (c.trust != reducer::SatelliteTrust::NotPaired) { ++tally.total; }
        if (c.live != models::LinkState::Connected) { continue; }
        ++tally.live;
        if (tally.firstLabel.isEmpty()) { tally.firstLabel = c.label; }
    }
    return tally;
}

QString moonlightLinkToken(source::moon::MoonlightLinkState link) {
    switch (link) {
    case source::moon::MoonlightLinkState::Linking:
        return QStringLiteral("linking");
    case source::moon::MoonlightLinkState::Live:
        return QStringLiteral("live");
    case source::moon::MoonlightLinkState::Failed:
        return QStringLiteral("failed");
    case source::moon::MoonlightLinkState::Idle:
    default:
        return QStringLiteral("idle");
    }
}

QString moonlightCustomErrorText(const QString& host, int httpPort,
                                 reducer::TransportFailure failure, int httpStatus) {
    if (failure == reducer::TransportFailure::Refused) {
        return QCoreApplication::translate(
                   "dish::qml::ConnectionsViewModel",
                   "That machine is reachable, but no Moonlight host is listening on port %1.")
            .arg(httpPort);
    }
    if (failure == reducer::TransportFailure::TimedOut) {
        return QCoreApplication::translate(
                   "dish::qml::ConnectionsViewModel",
                   "%1 did not answer in time on port %2. Check that it is awake and on the same "
                   "network.")
            .arg(host)
            .arg(httpPort);
    }
    if (httpStatus != 0) {
        return QCoreApplication::translate("dish::qml::ConnectionsViewModel",
                                           "The host at %1:%2 did not answer as a Moonlight host.")
            .arg(host)
            .arg(httpPort);
    }
    return QCoreApplication::translate(
               "dish::qml::ConnectionsViewModel",
               "Could not reach %1:%2. Check the address and make sure Sunshine, Apollo, or Wolf "
               "is running.")
        .arg(host)
        .arg(httpPort);
}

QString customAddressErrorText(net::CustomAddressError error, bool emptyHasMessage) {
    switch (error) {
    case net::CustomAddressError::Empty:
        return emptyHasMessage ? QCoreApplication::translate("dish::qml::ConnectionsViewModel",
                                                             "Enter an address or hostname.")
                               : QString();
    case net::CustomAddressError::InvalidScheme:
        return QCoreApplication::translate(
            "dish::qml::ConnectionsViewModel",
            "Enter an address or hostname without http:// or https://.");
    case net::CustomAddressError::InvalidAddress:
    case net::CustomAddressError::MalformedBrackets:
        return QCoreApplication::translate(
            "dish::qml::ConnectionsViewModel",
            "Enter an IPv4 address or hostname, optionally with :port.");
    case net::CustomAddressError::InvalidPort:
        return QCoreApplication::translate("dish::qml::ConnectionsViewModel",
                                           "Port must be between 1 and 65535.");
    case net::CustomAddressError::BareIpv6:
        return QCoreApplication::translate(
            "dish::qml::ConnectionsViewModel",
            "Satellite only accepts IPv4 addresses. Wrap IPv6 hosts in brackets for Moonlight.");
    case net::CustomAddressError::SatelliteIpv6:
        return QCoreApplication::translate("dish::qml::ConnectionsViewModel",
                                           "Satellite only accepts IPv4 addresses or hostnames.");
    case net::CustomAddressError::None:
        return {};
    }
    return {};
}

namespace {

std::vector<reducer::HostCandidate>
collectHostCandidates(const std::vector<composer::ConnectionRow>& satRows,
                      const QList<models::DiscoveredServer>& satDiscovered,
                      const QList<source::moon::MoonlightRow>& moonRows) {
    std::vector<reducer::HostCandidate> candidates;
    candidates.reserve(satRows.size() + static_cast<std::size_t>(satDiscovered.size()) +
                       static_cast<std::size_t>(moonRows.size()));
    QSet<QString> pairedSatIds;
    for (const auto& r : satRows) {
        const bool isPaired = r.trust != reducer::SatelliteTrust::NotPaired;
        if (isPaired) { pairedSatIds.insert(QString::fromStdString(r.id)); }
        reducer::HostCandidate c;
        c.id = r.id;
        c.name = r.label;
        c.ipv4 = r.ip;
        c.protocol = reducer::HostProtocol::Satellite;
        c.paired = isPaired;
        candidates.push_back(std::move(c));
    }
    for (const auto& s : satDiscovered) {
        reducer::HostCandidate c;
        c.id = s.id().toStdString();
        c.name = s.name.toStdString();
        c.ipv4 = s.ip.toStdString();
        c.protocol = reducer::HostProtocol::Satellite;
        c.paired = pairedSatIds.contains(s.id());
        candidates.push_back(std::move(c));
    }
    for (const auto& row : moonRows) {
        reducer::HostCandidate c;
        c.id = row.uuid.toStdString();
        c.name = row.name.toStdString();
        c.ipv4 = row.address.toStdString();
        c.mac = row.macAddress.toStdString();
        c.protocol = hostProtocolForMoonlightVendor(row.vendor);
        c.paired = row.paired;
        candidates.push_back(std::move(c));
    }
    return candidates;
}

QVariantMap projectMoonlightHostRow(const source::moon::MoonlightRow& row) {
    QVariantMap m;
    m[QStringLiteral("uuid")] = row.uuid;
    m[QStringLiteral("name")] = row.name;
    m[QStringLiteral("address")] = row.address;
    m[QStringLiteral("paired")] = row.paired;
    m[QStringLiteral("discovered")] = row.discovered;
    m[QStringLiteral("link")] = moonlightLinkToken(row.link);
    m[QStringLiteral("trust")] = QString::fromLatin1(moonlight::hostTrustToken(row.trust));
    m[QStringLiteral("phase")] = QString::fromLatin1(moonlight::hostPhaseToken(row.phase));
    m[QStringLiteral("controllers")] = row.controllers;
    m[QStringLiteral("appId")] = row.lastAppId;
    m[QStringLiteral("appName")] = row.lastAppName;
    m[QStringLiteral("lastAppName")] = row.lastAppName;
    m[QStringLiteral("controllerType")] = row.controllerType;
    m[QStringLiteral("vendor")] = row.vendor;
    m[QStringLiteral("macAddress")] = row.macAddress;
    m[QStringLiteral("tier")] =
        tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
    return m;
}

} // namespace

QVariantList projectMoonlightHosts(const std::vector<composer::ConnectionRow>& satRows,
                                   const QList<models::DiscoveredServer>& satDiscovered,
                                   const QList<source::moon::MoonlightRow>& moonRows) {
    const auto candidates = collectHostCandidates(satRows, satDiscovered, moonRows);
    const auto deduped = reducer::deduplicateLanHosts(candidates);
    QSet<QString> suppressedMoonlightIds;
    for (const auto& group : deduped) {
        for (const auto& alt : group.alternates) {
            if (alt.protocol != reducer::HostProtocol::Satellite && !alt.paired) {
                suppressedMoonlightIds.insert(QString::fromStdString(alt.id));
            }
        }
    }

    QVariantList out;
    for (const auto& row : moonRows) {
        if (suppressedMoonlightIds.contains(row.uuid)) { continue; }
        out.append(projectMoonlightHostRow(row));
    }
    return out;
}

QVariantList
projectDiscoveredServers(const QList<models::DiscoveredServer>& discovered,
                         const QSet<QString>& pairedRowIds,
                         const std::vector<composer::ConnectionRow>& rememberedUnpaired,
                         const QSet<QString>& pairingIds, const QSet<QString>& rememberedIds) {
    QVariantList out;
    QSet<QString> seen;
    for (const auto& s : reducer::serversVisibleInFound(discovered, pairedRowIds)) {
        const QString id = s.id();
        seen.insert(id);
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = models::discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        m[QStringLiteral("discovered")] = true;
        m[QStringLiteral("remembered")] = rememberedIds.contains(id);
        m[QStringLiteral("pairing")] = pairingIds.contains(id);
        out.append(m);
    }
    for (const auto& row : rememberedUnpaired) {
        if (!row.remembered || row.trust != reducer::SatelliteTrust::NotPaired) { continue; }
        const QString id = QString::fromStdString(row.id);
        if (pairedRowIds.contains(id) || seen.contains(id)) { continue; }
        seen.insert(id);
        QVariantMap m;
        m[QStringLiteral("name")] = QString::fromStdString(row.label);
        m[QStringLiteral("ip")] = QString::fromStdString(row.ip);
        m[QStringLiteral("udpPort")] = row.udpPort;
        m[QStringLiteral("pairPort")] = models::kDefaultPairPort;
        m[QStringLiteral("httpPort")] = models::kDefaultHttpPort;
        m[QStringLiteral("machineId")] = QString();
        m[QStringLiteral("source")] = QString();
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("tier")] = tokens::tierToken(row.tier);
        m[QStringLiteral("discovered")] = false;
        m[QStringLiteral("remembered")] = true;
        m[QStringLiteral("pairing")] =
            pairingIds.contains(id) || row.live == reducer::UiLinkState::Connecting;
        out.append(m);
    }
    return out;
}

PartitionedSatelliteRows partitionSatelliteRows(const std::vector<composer::ConnectionRow>& rows) {
    PartitionedSatelliteRows out;
    for (const auto& row : rows) {
        if (row.trust == reducer::SatelliteTrust::NotPaired) {
            out.unpaired.push_back(row);
        } else {
            out.pairedIds.insert(QString::fromStdString(row.id));
            out.paired.push_back(row);
        }
    }
    return out;
}

QVariantList projectDiscoveredServersFor(const std::vector<composer::ConnectionRow>& allRows,
                                         const net::WifiConnectionManager* wifi) {
    if (wifi == nullptr) { return {}; }
    QSet<QString> pairedIds;
    QSet<QString> pairingIds;
    QSet<QString> rememberedIds;
    std::vector<composer::ConnectionRow> rememberedUnpaired;
    for (const auto& row : allRows) {
        const QString id = QString::fromStdString(row.id);
        if (row.remembered) { rememberedIds.insert(id); }
        if (row.trust != reducer::SatelliteTrust::NotPaired) {
            pairedIds.insert(id);
            continue;
        }
        if (wifi->isPairingInFlight(id) || row.live == reducer::UiLinkState::Connecting) {
            pairingIds.insert(id);
        }
        if (row.remembered) { rememberedUnpaired.push_back(row); }
    }
    const QString reverseId = wifi->reversePairingServerId();
    if (!reverseId.isEmpty() &&
        wifi->reversePairingPhase() == net::ReversePairingPhase::AwaitingApproval) {
        pairingIds.insert(reverseId);
    }
    return projectDiscoveredServers(wifi->discoveredServers(), pairedIds, rememberedUnpaired,
                                    pairingIds, rememberedIds);
}

QVariantMap projectConnectionDetail(const QString& connectionId,
                                    const std::optional<composer::ConnectionRow>& summary,
                                    const net::WifiConnectionManager* wifi,
                                    const source::moon::MoonlightManager* moonlight,
                                    const std::function<int(const QString&)>& hostBoundSlotCount,
                                    const composer::PowerLifecycleBridge* power) {
    QVariantMap out;
    if (connectionId.isEmpty()) { return out; }

    if (moonlight != nullptr) {
        if (const auto moon = moonlight->row(connectionId)) {
            const int slotsCount = hostBoundSlotCount ? hostBoundSlotCount(connectionId) : 0;
            return projectMoonlightDetail(*moon, moonlight->isRemembered(connectionId), slotsCount,
                                          power);
        }
    }

    if (!summary.has_value()) {
        std::optional<models::DiscoveredServer> found =
            wifi != nullptr ? wifi->resolveKnownServer(connectionId) : std::nullopt;
        if (!found.has_value() && wifi != nullptr) {
            for (const auto& s : wifi->discoveredServers()) {
                if (s.id() == connectionId) {
                    found = s;
                    break;
                }
            }
        }
        if (!found.has_value()) {
            out[QStringLiteral("exists")] = false;
            return out;
        }
        const QString foundMac =
            !found->macAddress.isEmpty()
                ? found->macAddress
                : (wifi != nullptr ? wifi->macAddressFor(connectionId) : QString());
        return projectFoundSatelliteDetail(
            connectionId, *found,
            wifi != nullptr ? wifi->trust(connectionId) : reducer::SatelliteTrust::NotPaired,
            wifi != nullptr && wifi->isPairingInFlight(connectionId), foundMac, power);
    }

    const auto* conn = wifi != nullptr ? wifi->get(connectionId) : nullptr;
    QString hostname;
    int httpPort = models::kDefaultHttpPort;
    bool rememberedSat = false;
    if (wifi != nullptr) {
        for (const auto& r : wifi->remembered()) {
            if (r.id == connectionId) {
                hostname = r.hostname;
                httpPort = r.httpPort;
                rememberedSat = true;
                break;
            }
        }
    }
    if (conn != nullptr) {
        if (hostname.isEmpty()) { hostname = conn->server().hostname; }
        httpPort = conn->server().httpPort;
    }
    const HostSessionFacts facts = conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
    out = basePcDetail(connectionId, QStringLiteral("satellite"));
    out[QStringLiteral("paired")] = summary->trust == reducer::SatelliteTrust::Paired;
    out[QStringLiteral("trust")] = tokens::satelliteTrustToken(summary->trust);
    out[QStringLiteral("remembered")] = rememberedSat || summary->remembered;
    out[QStringLiteral("discovered")] = summary->discovered;
    out[QStringLiteral("pairing")] = wifi != nullptr && wifi->isPairingInFlight(connectionId);
    out[QStringLiteral("retrying")] = summary->retrying;
    out[QStringLiteral("label")] = QString::fromStdString(summary->label);
    out[QStringLiteral("address")] = QString::fromStdString(summary->ip);
    out[QStringLiteral("hostname")] = hostname;
    out[QStringLiteral("httpPort")] = httpPort;
    out[QStringLiteral("udpPort")] = summary->udpPort;
    out[QStringLiteral("canEditAddress")] = rememberedSat;
    out[QStringLiteral("live")] = reducer::isLiveLink(summary->live);
    out[QStringLiteral("appliedEpoch")] = facts.appliedEpoch;
    out[QStringLiteral("hostEpoch")] = facts.hostEpoch;
    out[QStringLiteral("missedAcks")] = facts.missedAcks;
    out[QStringLiteral("activeControllers")] = static_cast<int>(facts.activeControllers);
    out[QStringLiteral("backendAvailable")] = reducer::satelliteBackendAvailabilityCode(
        facts.capsBackendAvailable, facts.backendAvailable, facts.activeControllers);
    out[QStringLiteral("hostBackend")] = tokens::hostBackendToken(reducer::hostBackendOf(
        facts.backendAvailable, facts.activeControllers, facts.capsBackendAvailable));
    out[QStringLiteral("latencyOneWayMs")] = summary->latencyOneWayMs;
    out[QStringLiteral("linkState")] = tokens::linkStateToken(summary->live);
    out[QStringLiteral("chip")] = tokens::chipToken(summary->chip);
    out[QStringLiteral("dotColor")] = tokens::dotToken(summary->dotColor);
    out[QStringLiteral("compat")] = tokens::compatToken(summary->compat);
    out[QStringLiteral("maxControllers")] = summary->maxControllers;
    out[QStringLiteral("yourSlots")] = summary->yourSlots;
    out[QStringLiteral("otherSlots")] = summary->otherSlots;
    out[QStringLiteral("mouseControlState")] = QString::fromStdString(summary->mouseControlState);
    out[QStringLiteral("pointerRefused")] = summary->pointerRefused;
    out[QStringLiteral("sessionFailure")] = QString::fromStdString(summary->sessionFailure);
    out[QStringLiteral("closeReason")] = QString::fromStdString(summary->closeReason);
    out[QStringLiteral("retryCountdownSec")] = summary->retryCountdownSec;
    out[QStringLiteral("settledProtocolVersion")] = summary->settledProtocolVersion;
    out[QStringLiteral("serverVersion")] = QString::fromStdString(summary->serverVersion);
    out[QStringLiteral("backendId")] = QString::fromStdString(summary->backendId);
    out[QStringLiteral("hapticAudioAvailable")] = summary->hapticAudioAvailable;
    out[QStringLiteral("hostMicAvailable")] = conn != nullptr && conn->hostMicAvailable();
    out[QStringLiteral("hostSpeakerAvailable")] = conn != nullptr && conn->hostSpeakerAvailable();
    out[QStringLiteral("hostSleepAllowed")] = conn != nullptr &&
                                              conn->lastCapabilities().has_value() &&
                                              conn->lastCapabilities()->hostPowerSleepSupported &&
                                              conn->lastCapabilities()->hostPowerSleepAllowed;
    out[QStringLiteral("latencyText")] =
        summary->latencySamples > 0
            ? QString::fromStdString(reducer::formatLatencyMs(summary->latencyOneWayMs))
            : QString();
    out[QStringLiteral("latencySamples")] = summary->latencySamples;
    out[QStringLiteral("macAddress")] =
        wifi != nullptr ? wifi->macAddressFor(connectionId) : QString();
    const bool live = reducer::isLiveLink(summary->live);
    out[QStringLiteral("canWake")] = !live && power != nullptr && power->canWakePc(connectionId);
    out[QStringLiteral("waking")] = power != nullptr && power->isWakingPc(connectionId);
    out[QStringLiteral("wakeStillWaiting")] =
        power != nullptr && power->isStillWaitingPc(connectionId);
    out[QStringLiteral("wakeTimedOut")] = power != nullptr && power->isWakeTimedOutPc(connectionId);
    return out;
}

QVariantList
projectLiveSessionEntries(const std::vector<composer::ConnectionRow>& satRows,
                          const QList<source::moon::MoonlightRow>& moonRows,
                          const std::function<int(const QString&)>& hostBoundSlotCount) {
    struct Entry {
        int severity = 0;
        QVariantMap map;
    };
    std::vector<Entry> items;
    for (const auto& r : satRows) {
        const bool interrupted =
            r.live == reducer::UiLinkState::Stale || r.retrying || !r.sessionFailure.empty();
        const bool recovering = r.retryCountdownSec > 0 || (interrupted && !r.boundSlotId.empty());
        const bool show =
            reducer::isLiveLink(r.live) || r.live == reducer::UiLinkState::Connecting || recovering;
        if (!show) { continue; }
        int sev = 0;
        if (r.live == reducer::UiLinkState::Stale || r.retrying || !r.sessionFailure.empty()) {
            sev = 3;
        } else if (r.live == reducer::UiLinkState::Unstable ||
                   r.live == reducer::UiLinkState::Connecting) {
            sev = 2;
        } else if (reducer::isLiveLink(r.live)) {
            sev = 1;
        }
        QVariantMap m;
        m[QStringLiteral("connectionId")] = QString::fromStdString(r.id);
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = QString::fromStdString(r.label);
        m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
        m[QStringLiteral("live")] = reducer::isLiveLink(r.live);
        m[QStringLiteral("latencyText")] =
            r.latencySamples > 0
                ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                : QString();
        m[QStringLiteral("sessionFailure")] = QString::fromStdString(r.sessionFailure);
        m[QStringLiteral("yourSlots")] = r.yourSlots;
        m[QStringLiteral("maxControllers")] = r.maxControllers;
        items.push_back(Entry{sev, std::move(m)});
    }
    for (const auto& moon : moonRows) {
        const bool live = moon.link == source::moon::MoonlightLinkState::Live;
        const bool linking = moon.link == source::moon::MoonlightLinkState::Linking;
        const bool failed = moon.link == source::moon::MoonlightLinkState::Failed;
        const int boundSlots = hostBoundSlotCount ? hostBoundSlotCount(moon.uuid) : 0;
        if (!live && !linking && !(failed && boundSlots > 0)) { continue; }
        QVariantMap m;
        m[QStringLiteral("connectionId")] = moon.uuid;
        m[QStringLiteral("kind")] = QStringLiteral("moonlight");
        m[QStringLiteral("label")] = moon.name.isEmpty() ? moon.address : moon.name;
        m[QStringLiteral("linkState")] =
            live ? QStringLiteral("connected")
                 : (linking ? QStringLiteral("connecting") : QStringLiteral("stale"));
        m[QStringLiteral("live")] = live;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("sessionFailure")] = failed ? QStringLiteral("unreachable") : QString();
        m[QStringLiteral("yourSlots")] = boundSlots;
        m[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
        items.push_back(Entry{failed ? 3 : (linking ? 2 : 1), std::move(m)});
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const Entry& a, const Entry& b) { return a.severity > b.severity; });
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (auto& item : items) { out.append(std::move(item.map)); }
    return out;
}

QVariantList
projectSavedConnectionCards(const ConnectionListModel& connectionModel,
                            const QList<source::moon::MoonlightRow>& moonRows,
                            const std::function<int(const QString&)>& hostBoundSlotCount,
                            bool availableOnly, const composer::PowerLifecycleBridge* power) {
    QList<ConnectionCard> cards;
    const auto names = connectionModel.roleNames();
    for (int i = 0; i < connectionModel.count(); ++i) {
        const auto index = connectionModel.index(i);
        QVariantMap row;
        for (auto role = names.cbegin(); role != names.cend(); ++role) {
            row.insert(QString::fromLatin1(role.value()), connectionModel.data(index, role.key()));
        }
        const auto link = row.value(QStringLiteral("linkState")).toString();
        const auto id = row.value(QStringLiteral("connectionId")).toString();
        if (row.value(QStringLiteral("trust")).toString() == QLatin1String("notPaired")) {
            continue;
        }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        const bool live = row.value(QStringLiteral("liveLink")).toBool();
        const bool ready = link == QLatin1String("ready");
        const int active = row.value(QStringLiteral("yourSlots")).toInt();
        const int other = row.value(QStringLiteral("otherSlots")).toInt();
        const int capacity = row.value(QStringLiteral("maxControllers")).toInt();
        const bool busy = row.value(QStringLiteral("sessionFailure")) == QStringLiteral("busy");
        row[QStringLiteral("canWake")] = !live && power != nullptr && power->canWakePc(id);
        row[QStringLiteral("waking")] = !live && power != nullptr && power->isWakingPc(id);
        row[QStringLiteral("wakeStillWaiting")] =
            !live && power != nullptr && power->isStillWaitingPc(id);
        row[QStringLiteral("wakeTimedOut")] =
            !live && power != nullptr && power->isWakeTimedOutPc(id);
        cards.append({row, live, ready, active, other, capacity, busy});
    }
    for (const auto& host : moonRows) {
        if (!host.paired) { continue; }
        const bool live = host.link == source::moon::MoonlightLinkState::Live;
        const bool reachable = host.reachable();
        const bool ready = reachable && host.phase != moonlight::HostPhase::Failed;
        QVariantMap row;
        row[QStringLiteral("connectionId")] = host.uuid;
        row[QStringLiteral("pcKey")] = QStringLiteral("moonlight:") + host.uuid;
        row[QStringLiteral("kind")] = QStringLiteral("moonlight");
        row[QStringLiteral("label")] = host.name.isEmpty() ? host.address : host.name;
        row[QStringLiteral("ip")] = host.address;
        row[QStringLiteral("liveLink")] = live;
        row[QStringLiteral("linkState")] = moonlightLinkToken(host.link);
        row[QStringLiteral("appName")] = host.lastAppName;
        const int bound = hostBoundSlotCount ? hostBoundSlotCount(host.uuid) : 0;
        row[QStringLiteral("yourSlots")] = bound;
        row[QStringLiteral("otherSlots")] = 0;
        row[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
        row[QStringLiteral("canWake")] = !reachable && !host.macAddress.isEmpty();
        row[QStringLiteral("waking")] =
            !reachable && power != nullptr && power->isWakingPc(host.uuid);
        row[QStringLiteral("wakeStillWaiting")] =
            !reachable && power != nullptr && power->isStillWaitingPc(host.uuid);
        row[QStringLiteral("wakeTimedOut")] =
            !reachable && power != nullptr && power->isWakeTimedOutPc(host.uuid);
        cards.append({row, live, ready, host.controllers, 0, kMoonlightSlotCapacity, false});
    }
    return connectionCards(std::move(cards), availableOnly);
}

QVariantList projectMoonlightApps(const source::moon::MoonlightManager* moonlight,
                                  const QString& uuid) {
    QVariantList out;
    if (moonlight == nullptr) { return out; }
    for (const auto& app : moonlight->apps(uuid)) {
        QVariantMap m;
        m[QStringLiteral("id")] = app.id;
        m[QStringLiteral("title")] = app.title;
        out.append(m);
    }
    return out;
}

QVariantMap projectMoonlightSession(const source::moon::MoonlightManager* moonlight,
                                    const QString& uuid, const QString& slotId) {
    if (moonlight == nullptr) { return {}; }
    const auto inputs = moonlight->uiInputs(uuid, slotId);
    const auto state = moonlight::sessionUiState(inputs);

    QString hostName;
    QString appId;
    QString appName;
    if (const auto row = moonlight->row(uuid)) {
        hostName = row->name;
        appId = row->lastAppId;
        appName = row->lastAppName;
    }
    QString refusal;
    if (const auto* session = moonlight->session(uuid)) {
        if (!session->appId().isEmpty()) {
            appId = session->appId();
            appName = session->appName();
        }
        refusal = session->refusalMessage();
    }
    int ordinal = slotId.isEmpty() ? 0 : inputs.otherControllers + 1;
    if (const auto number = moonlight->controllerNumber(slotId)) {
        ordinal = static_cast<int>(*number) + 1;
    }

    QVariantMap m;
    m[QStringLiteral("state")] = QString::fromLatin1(moonlight::sessionUiToken(state));
    m[QStringLiteral("blocksApply")] = moonlight::sessionUiBlocksApply(state);
    m[QStringLiteral("trust")] =
        QString::fromLatin1(moonlight::hostTrustToken(moonlight::hostTrust(inputs)));
    m[QStringLiteral("controllers")] = moonlight->controllerCount(uuid);
    m[QStringLiteral("maxControllers")] = static_cast<int>(moonlight::kMaxPads);
    m[QStringLiteral("pairingReason")] = moonlight->pairingRefusedReason(uuid);
    m[QStringLiteral("refusal")] = refusal;
    m[QStringLiteral("hostName")] = hostName;
    m[QStringLiteral("appId")] = appId;
    m[QStringLiteral("appName")] = appName;
    m[QStringLiteral("controllerNumber")] = ordinal;
    return m;
}

QVariantMap projectTestDiscoveredDetail(const QString& connectionId,
                                        const QVariantList& discovered) {
    for (const QVariant& v : discovered) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == connectionId) {
            QVariantMap out = basePcDetail(connectionId, QStringLiteral("satellite"));
            for (auto it = m.cbegin(); it != m.cend(); ++it) { out.insert(it.key(), it.value()); }
            out[QStringLiteral("exists")] = true;
            out[QStringLiteral("connectionId")] = connectionId;
            out[QStringLiteral("kind")] = QStringLiteral("satellite");
            out[QStringLiteral("label")] = m.value(QStringLiteral("name"));
            out[QStringLiteral("address")] = m.value(QStringLiteral("ip"));
            out[QStringLiteral("paired")] = false;
            out[QStringLiteral("trust")] = QStringLiteral("notPaired");
            out[QStringLiteral("discovered")] = true;
            out[QStringLiteral("remembered")] = false;
            out[QStringLiteral("pairing")] = false;
            out[QStringLiteral("live")] = false;
            out[QStringLiteral("linkState")] = QStringLiteral("found");
            out[QStringLiteral("chip")] = QStringLiteral("found");
            out[QStringLiteral("maxControllers")] = 4;
            return out;
        }
    }
    return QVariantMap{{QStringLiteral("exists"), false}};
}

ReadyPcSummary summarizeReadyPcs(const std::vector<composer::ConnectionRow>& satRows,
                                 const QList<source::moon::MoonlightRow>& moonRows) {
    ReadyPcSummary out;
    for (const auto& r : satRows) {
        if (r.trust != reducer::SatelliteTrust::Paired) { continue; }
        if (reducer::isLiveLink(r.live) || r.live == reducer::UiLinkState::Ready) {
            ++out.count;
            if (out.firstName.isEmpty()) { out.firstName = QString::fromStdString(r.label); }
        }
    }
    for (const auto& moon : moonRows) {
        const bool ready =
            moon.paired && moon.reachable() && moon.phase != moonlight::HostPhase::Failed;
        if (ready) {
            ++out.count;
            if (out.firstName.isEmpty()) {
                out.firstName = moon.name.isEmpty() ? moon.address : moon.name;
            }
        }
    }
    return out;
}

QVariantMap projectMoonlightPairing(const source::moon::MoonlightManager* moonlight) {
    QVariantMap m;
    m[QStringLiteral("active")] = moonlight != nullptr && moonlight->pairingActive();
    m[QStringLiteral("pin")] = moonlight != nullptr ? moonlight->pairingPin() : QString();
    m[QStringLiteral("host")] = moonlight != nullptr ? moonlight->pairingHostUuid() : QString();
    return m;
}

QVariantMap projectReversePairing(const net::WifiConnectionManager* wifi) {
    QVariantMap m;
    if (wifi == nullptr) {
        m[QStringLiteral("phase")] = QStringLiteral("idle");
        m[QStringLiteral("pin")] = QString();
        m[QStringLiteral("serverName")] = QString();
        m[QStringLiteral("serverId")] = QString();
        m[QStringLiteral("remainingSec")] = 0;
        m[QStringLiteral("retryAfterSec")] = 0;
        return m;
    }
    m[QStringLiteral("phase")] = reversePairingPhaseToken(wifi->reversePairingPhase());
    m[QStringLiteral("pin")] = wifi->reversePairingPin();
    m[QStringLiteral("serverName")] = wifi->reversePairingServerName();
    m[QStringLiteral("serverId")] = wifi->reversePairingServerId();
    m[QStringLiteral("remainingSec")] = wifi->reversePairingRemainingSec();
    m[QStringLiteral("retryAfterSec")] = wifi->reversePairingRetryAfterSec();
    return m;
}

ParsedAddressAction parseCustomAddressAction(const QString& rawAddress, const QString& transport,
                                             int udpPort, bool emptyHasMessage) {
    ParsedAddressAction out;
    net::CustomTransport requested = net::CustomTransport::Auto;
    const QString lowerTransport = transport.trimmed().toLower();
    if (lowerTransport == QLatin1String("satellite")) {
        requested = net::CustomTransport::Satellite;
    } else if (lowerTransport == QLatin1String("moonlight")) {
        requested = net::CustomTransport::Moonlight;
    }

    const auto parsed = net::parseCustomConnection(rawAddress.toStdString(), requested);
    if (!parsed.ok) {
        out.errorText = customAddressErrorText(parsed.error, emptyHasMessage);
        return out;
    }
    if (parsed.transport != net::CustomTransport::Moonlight && (udpPort < 0 || udpPort > 65535)) {
        out.errorText = QCoreApplication::translate("dish::qml::ConnectionsViewModel",
                                                    "UDP port must be between 1 and 65535.");
        return out;
    }
    out.ok = true;
    out.transport = parsed.transport;
    out.host = QString::fromStdString(parsed.host);
    if (parsed.transport == net::CustomTransport::Moonlight) {
        out.httpPort = (parsed.port > 0 && parsed.port != 47984) ? parsed.port : 47989;
        out.udpPort = 0;
    } else {
        out.httpPort = parsed.port > 0 ? parsed.port : models::kDefaultHttpPort;
        out.udpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;
    }
    return out;
}

composer::ConnectionRow makeTestPairedConnectionRow(const QString& id, const QString& label,
                                                    const QString& ip) {
    composer::ConnectionRow row;
    row.id = id.toStdString();
    row.label = label.toStdString();
    row.ip = ip.toStdString();
    row.live = reducer::UiLinkState::Connected;
    row.trust = reducer::SatelliteTrust::Paired;
    row.remembered = true;
    row.discovered = true;
    row.dotColor = reducer::DotColor::Success;
    row.maxControllers = kDefaultSatelliteSlotCapacity;
    return row;
}

QVariantMap makeTestDiscoveredEntry(const QString& id, const QString& name, const QString& ip) {
    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("ip"), ip},
        {QStringLiteral("udpPort"), models::kDefaultUdpPort},
        {QStringLiteral("pairPort"), models::kDefaultPairPort},
        {QStringLiteral("httpPort"), models::kDefaultHttpPort},
        {QStringLiteral("machineId"), id},
        {QStringLiteral("source"), QStringLiteral("mDNS")},
        {QStringLiteral("tier"), QStringLiteral("primary")},
    };
}

QVariantMap makeTestReverseAwaitingState(const QString& serverId, const QVariantList& discovered) {
    QString name = serverId;
    for (const QVariant& v : discovered) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == serverId) {
            name = m.value(QStringLiteral("name")).toString();
            break;
        }
    }
    return QVariantMap{
        {QStringLiteral("phase"), QStringLiteral("awaiting")},
        {QStringLiteral("pin"), QStringLiteral("4281")},
        {QStringLiteral("serverName"), name},
        {QStringLiteral("serverId"), serverId},
        {QStringLiteral("remainingSec"), 120},
        {QStringLiteral("retryAfterSec"), 0},
    };
}

ProbeMatchTarget targetForProbeMatch(reducer::HostProtocol protocol, const QString& host, int port,
                                     const QString& detectedName, const QString& explicitName) {
    ProbeMatchTarget out;
    out.label = !explicitName.trimmed().isEmpty() ? explicitName.trimmed() : detectedName;
    if (protocol == reducer::HostProtocol::Satellite) {
        out.address =
            port != models::kDefaultHttpPort ? QStringLiteral("%1:%2").arg(host).arg(port) : host;
        out.transport = QStringLiteral("satellite");
        out.udpPort = models::kDefaultUdpPort;
    } else {
        out.address = port != moonproto::kDefaultHttpPort
                          ? QStringLiteral("%1:%2").arg(host).arg(port)
                          : host;
        out.transport = QStringLiteral("moonlight");
        out.udpPort = 0;
    }
    return out;
}

} // namespace dish::qml
