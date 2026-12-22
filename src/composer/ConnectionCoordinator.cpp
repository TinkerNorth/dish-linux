// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ConnectionCoordinator.h"

#include <algorithm>

namespace dish::composer {

namespace {

// Kept at the Qt boundary so the composer and reducers carry no Network
// dependency.
reducer::SessionPresence presenceOf(net::SessionState state) {
    switch (state) {
    case net::SessionState::Idle:
        return reducer::SessionPresence::Idle;
    case net::SessionState::Linking:
        return reducer::SessionPresence::Linking;
    case net::SessionState::Live:
        return reducer::SessionPresence::Live;
    case net::SessionState::Faltering:
        return reducer::SessionPresence::Faltering;
    case net::SessionState::Stale:
    default:
        return reducer::SessionPresence::Stale;
    }
}

} // namespace

ConnectionCoordinator::ConnectionCoordinator(net::WifiConnectionManager* wifi,
                                             net::ConnectionHub* hub, QObject* parent)
    : QObject(parent), wifi_(wifi), hub_(hub), sessions_({}), remembered_({}), discoveredIds_({}),
      bindings_({}), staleIds_({}) {
    composer_ = std::make_unique<ConnectionsComposer>(sessions_, remembered_, discoveredIds_,
                                                      bindings_, staleIds_);
    composerSub_ = composer_->state().subscribe(
        [this](const std::vector<ConnectionRow>&) { emit connectionsChanged(); },
        /*emitCurrent=*/false);

    QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this, [this] {
        refreshSessions();
        refreshRemembered();
    });
    QObject::connect(wifi_, &net::WifiConnectionManager::discoveredChanged, this, [this] {
        refreshDiscovered();
        refreshRemembered();
    });
    // The 1 s latency tick refreshes sessions WITHOUT the poolChanged fan-out
    // (which re-runs the hub/AppModel rebuilds); distinct-until-changed then
    // passes only the readouts that actually moved.
    QObject::connect(wifi_, &net::WifiConnectionManager::poolTelemetryChanged, this,
                     [this] { refreshSessions(); });
    QObject::connect(hub_, &net::ConnectionHub::changed, this,
                     &ConnectionCoordinator::refreshBindings);

    // Eager, so a subscriber attached right after construction sees the current
    // world rather than waiting for the first signal.
    refreshSessions();
    refreshRemembered();
    refreshDiscovered();
    refreshBindings();
}

ConnectionCoordinator::~ConnectionCoordinator() = default;

void ConnectionCoordinator::refreshSessions() {
    std::vector<SessionSnapshot> next;
    std::vector<std::string> stale;
    const auto& conns = wifi_->connections();
    next.reserve(static_cast<std::size_t>(conns.size()));
    for (auto it = conns.begin(); it != conns.end(); ++it) {
        const net::WifiConnection* conn = it.value();
        if (conn == nullptr) { continue; }
        const auto& server = conn->server();
        SessionSnapshot s;
        s.id = conn->id().toStdString();
        s.presence = presenceOf(conn->state());
        s.name = server.name.toStdString();
        s.ip = (server.ip.isEmpty() ? server.hostname : server.ip).toStdString();
        s.udpPort = server.udpPort;
        // Already display-rounded by the alive-poll, so exact == keys
        // distinct-until-changed on visible moves only.
        s.latencyOneWayMs = conn->latencyOneWayMs();
        s.latencySamples = conn->latencySamples();
        s.compat = conn->protocolCompat();
        s.maxControllers = conn->maxControllers();
        s.yourSlots = conn->yourSlots();
        s.otherSlots = conn->otherSlots();
        s.mouseControlState = conn->mouseControlStateToken().toStdString();
        s.pointerRefused = conn->pointerRefused();
        s.sessionFailure = conn->sessionFailureToken().toStdString();
        s.closeReason = conn->lastCloseReasonToken().toStdString();
        s.retryCountdownSec = conn->retryCountdownSec();
        s.settledProtocolVersion = conn->settledProtocolVersion();
        if (const auto& caps = conn->lastCapabilities()) {
            s.serverVersion = caps->serverVersion.toStdString();
            s.backendId = caps->backendId.toStdString();
        }
        const auto capsAvail = conn->capabilitiesBackendAvailable();
        int ackAvail = -1;
        int ackActive = -1;
        if (const auto client = conn->client()) {
            if (const auto ack = client->latestHeartbeatAck()) {
                ackAvail = ack->backendAvailable ? 1 : 0;
                ackActive = static_cast<int>(ack->totalActiveControllers);
            }
        }
        s.hostBackend = reducer::hostBackendOf(ackAvail, ackActive, capsAvail);
        s.backendAvailable =
            reducer::satelliteBackendAvailabilityCode(capsAvail, ackAvail, ackActive);
        s.hapticAudioAvailable = conn->hostHapticAudioAvailable();
        next.push_back(std::move(s));
        // Mark the id stale too, so a remembered row at the same id keeps
        // reading "Needs pairing" after the live row is gone.
        if (conn->state() == net::SessionState::Stale) {
            stale.push_back(conn->id().toStdString());
        }
    }
    std::sort(next.begin(), next.end(),
              [](const SessionSnapshot& a, const SessionSnapshot& b) { return a.id < b.id; });
    std::sort(stale.begin(), stale.end());
    sessions_.set(std::move(next));
    staleIds_.set(std::move(stale));
}

void ConnectionCoordinator::refreshRemembered() {
    std::vector<RememberedSnapshot> next;
    const auto remembered = wifi_->remembered();
    next.reserve(static_cast<std::size_t>(remembered.size()));
    for (const auto& r : remembered) {
        RememberedSnapshot s;
        s.id = r.id.toStdString();
        s.name = r.name.toStdString();
        s.ip = (r.ip.isEmpty() ? r.hostname : r.ip).toStdString();
        s.udpPort = r.udpPort;
        next.push_back(std::move(s));
    }
    std::sort(next.begin(), next.end(),
              [](const RememberedSnapshot& a, const RememberedSnapshot& b) { return a.id < b.id; });
    remembered_.set(std::move(next));
}

void ConnectionCoordinator::refreshDiscovered() {
    std::vector<std::string> next;
    const auto discovered = wifi_->discoveredServers();
    next.reserve(static_cast<std::size_t>(discovered.size()));
    for (const auto& s : discovered) { next.push_back(s.id().toStdString()); }
    std::sort(next.begin(), next.end());
    next.erase(std::unique(next.begin(), next.end()), next.end());
    discoveredIds_.set(std::move(next));
}

void ConnectionCoordinator::refreshBindings() {
    std::vector<Binding> next;
    const auto bindings = hub_->bindings();
    next.reserve(static_cast<std::size_t>(bindings.size()));
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        next.push_back({it.key().toStdString(), it.value().toStdString()});
    }
    std::sort(next.begin(), next.end(),
              [](const Binding& a, const Binding& b) { return a.slotId < b.slotId; });
    bindings_.set(std::move(next));
}

std::optional<ConnectionRow> ConnectionCoordinator::summary(const std::string& id) const {
    const auto rows = composer_->state().value();
    for (const auto& r : rows) {
        if (r.id == id) { return r; }
    }
    return std::nullopt;
}

void ConnectionCoordinator::bind(const QString& slotId, const QString& connectionId) {
    hub_->bind(slotId, connectionId);
}

void ConnectionCoordinator::unbind(const QString& slotId) { hub_->unbind(slotId); }

void ConnectionCoordinator::forgetConnection(const QString& connectionId) {
    // Unbind before forgetting: the detach needs the host still on file.
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        if (it.value() == connectionId) { hub_->unbind(it.key()); }
    }
    wifi_->forget(connectionId);
    // forget() only fires poolChanged when there was a LIVE connection to drop,
    // so a remembered-but-offline satellite would otherwise linger in the list.
    refreshRemembered();
    refreshSessions();
}

void ConnectionCoordinator::autoReconnectAll() { wifi_->autoReconnectAll(); }

void ConnectionCoordinator::reconnectConnection(const QString& connectionId) {
    // Check whether discovery already sees this host (so we skip a redundant scan),
    // while always resolving through WifiConnectionManager::resolveKnownServer so
    // persisted hostname, custom name, and custom UDP port overrides are preserved.
    bool seenByDiscovery = false;
    for (const auto& s : wifi_->discoveredServers()) {
        if (s.id() == connectionId) {
            seenByDiscovery = true;
            break;
        }
    }
    if (!seenByDiscovery) { wifi_->startDiscovery(); }
    if (const auto target = wifi_->resolveKnownServer(connectionId)) { wifi_->connectTo(*target); }
}

void ConnectionCoordinator::disconnectConnection(const QString& connectionId) {
    wifi_->disconnectByUser(connectionId);
}

void ConnectionCoordinator::prepareForSleep() { wifi_->prepareForSleep(); }

void ConnectionCoordinator::resumeFromSleep() { wifi_->resumeFromSleep(); }

} // namespace dish::composer
