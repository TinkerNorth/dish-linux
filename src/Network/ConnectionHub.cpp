// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "ConnectionHub.h"

#include <QSet>

#include <algorithm>

namespace dish::net {

ConnectionHub::ConnectionHub(WifiConnectionManager* wifi, ConnectionStore* store, QObject* parent)
    : QObject(parent), wifi_(wifi), store_(store) {
    QObject::connect(wifi_, &WifiConnectionManager::poolChanged, this, &ConnectionHub::rebuild);
    // A scan moves Idle paired entries between Ready and Saved, so every row's
    // LinkState has to be re-derived.
    QObject::connect(wifi_, &WifiConnectionManager::discoveredChanged, this,
                     &ConnectionHub::rebuild);
    // Otherwise a rejected controller-add leaves a phantom binding: the slot card
    // claims it is bound while the satellite has no controller for it.
    QObject::connect(wifi_, &WifiConnectionManager::slotRegistrationFailed, this,
                     &ConnectionHub::unbind);
    rebuild();
}

namespace {

// An Idle or absent session is Ready when discovery can still see the host and Saved when it
// cannot: both are "not connected", but only one of them is one tap away.
models::LinkState idleState(const QSet<QString>& discoveredIds, const QString& id) {
    return discoveredIds.contains(id) ? models::LinkState::Ready : models::LinkState::Saved;
}

models::LinkState liveStateOf(const SessionState state, const QSet<QString>& discoveredIds,
                              const QString& id) {
    switch (state) {
    case SessionState::Live:
        return models::LinkState::Connected;
    case SessionState::Linking:
        return models::LinkState::Connecting;
    case SessionState::Faltering:
        // Entered at >=2 consecutive missed acks, recovers on the next.
        return models::LinkState::Unstable;
    case SessionState::Stale:
        // The heartbeat dropped or a reconnect's pair came back AuthRequired. The chip reads
        // "Needs pairing" while the manager keeps retrying silently.
        return models::LinkState::Stale;
    case SessionState::Idle:
        return idleState(discoveredIds, id);
    }
    // Unreachable: the switch is exhaustive over SessionState and carries no default, so a new
    // state is a compile error rather than a silent Saved.
    return models::LinkState::Saved;
}

} // namespace

// Every id the screen can show: one that has a live connection object, one that is only
// remembered, or both.
QSet<QString>
ConnectionHub::knownIds(const QHash<QString, models::RememberedWifi>& remembered) const {
    QSet<QString> ids;
    for (auto it = wifi_->connections().begin(); it != wifi_->connections().end(); ++it) {
        ids.insert(it.key());
    }
    for (auto it = remembered.begin(); it != remembered.end(); ++it) { ids.insert(it.key()); }
    return ids;
}

QStringList ConnectionHub::boundSlotsFor(const QString& id) const {
    QStringList slotsForId;
    for (auto it = bindings_.begin(); it != bindings_.end(); ++it) {
        if (it.value() == id) { slotsForId.append(it.key()); }
    }
    slotsForId.sort();
    return slotsForId;
}

// The first slot this connection is bound to, if any (backward-compatible view
// alongside `boundSlotIds`).
std::optional<QString> ConnectionHub::boundSlotFor(const QString& id) const {
    const QStringList slotsForId = boundSlotsFor(id);
    if (slotsForId.isEmpty()) { return std::nullopt; }
    return slotsForId.first();
}

// Null for an id whose server record is not usable, which is how a half-written remembered entry
// leaves the list rather than showing as a nameless row.
std::optional<models::ConnectionSummary>
ConnectionHub::summaryFor(const QString& id,
                          const QHash<QString, models::RememberedWifi>& remembered,
                          const QSet<QString>& discoveredIds) const {
    auto* conn = wifi_->get(id);
    const models::DiscoveredServer server =
        (conn != nullptr) ? conn->server() : remembered.value(id).toDiscovered();
    if (!server.isValid()) { return std::nullopt; }

    const QString displayHost = server.ip.isEmpty() ? server.hostname : server.ip;
    models::ConnectionSummary s;
    s.id = id;
    s.label = server.name.isEmpty() ? displayHost : server.name;
    s.detail = QStringLiteral("%1 • UDP %2").arg(displayHost).arg(server.udpPort);
    s.live = (conn != nullptr) ? liveStateOf(conn->state(), discoveredIds, id)
                               : idleState(discoveredIds, id);
    s.boundSlotIds = boundSlotsFor(id);
    if (!s.boundSlotIds.isEmpty()) { s.boundSlotId = s.boundSlotIds.first(); }
    return s;
}

void ConnectionHub::rebuild() {
    QHash<QString, models::RememberedWifi> remembered;
    for (const auto& r : store_->remembered()) { remembered.insert(r.id, r); }

    QSet<QString> discoveredIds;
    for (const auto& s : wifi_->discoveredServers()) { discoveredIds.insert(s.id()); }

    const QSet<QString> ids = knownIds(remembered);
    QList<models::ConnectionSummary> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (auto s = summaryFor(id, remembered, discoveredIds)) { out.append(std::move(*s)); }
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.label < b.label; });
    summaries_ = std::move(out);
    emit changed();
}

QHash<QString, QString> ConnectionHub::bindings() const {
    std::lock_guard<thread::TrackedMutex> lock(bindingsMtx_);
    return bindings_;
}

void ConnectionHub::publishBindings(QHash<QString, QString> next) {
    std::lock_guard<thread::TrackedMutex> lock(bindingsMtx_);
    bindings_ = std::move(next);
}

std::optional<models::ConnectionSummary> ConnectionHub::summary(const QString& id) const {
    for (const auto& s : summaries_) {
        if (s.id == id) { return s; }
    }
    return std::nullopt;
}

WifiConnection::AttachSlotRequest ConnectionHub::buildAttachRequest(const QString& slotId) const {
    WifiConnection::AttachSlotRequest req;
    req.slotId = slotId;
    req.hasLightbar = lightbarCapabilityFn_ && lightbarCapabilityFn_(slotId);
    req.hasMotion = motionCapabilityFn_ && motionCapabilityFn_(slotId);
    req.hasRumble = rumbleCapabilityFn_ && rumbleCapabilityFn_(slotId);
    req.hasTriggerEffects = triggerEffectsCapabilityFn_ && triggerEffectsCapabilityFn_(slotId);
    req.hasPlayerLeds = playerLedsCapabilityFn_ && playerLedsCapabilityFn_(slotId);
    req.hasMic = micCapabilityFn_ && micCapabilityFn_(slotId);
    req.hasSpeaker = speakerCapabilityFn_ && speakerCapabilityFn_(slotId);
    req.hasHapticAudio = hapticAudioCapabilityFn_ && hapticAudioCapabilityFn_(slotId);
    req.hasExtendedButtons = extendedButtonsCapabilityFn_ && extendedButtonsCapabilityFn_(slotId);
    req.controllerType = controllerTypeFn_ ? controllerTypeFn_(slotId) : 0;
    req.touchpadMode = touchpadModeFn_ ? touchpadModeFn_(slotId) : proto::kTouchpadModeOff;
    return req;
}

void ConnectionHub::bind(const QString& slotId, const QString& connectionId) {
    QHash<QString, QString> current = bindings_;
    const QString previousConnectionId = current.value(slotId);
    if (!previousConnectionId.isEmpty() && previousConnectionId != connectionId) {
        if (auto* prevConn = wifi_->get(previousConnectionId)) { prevConn->detachSlot(slotId); }
    }
    current.insert(slotId, connectionId);
    publishBindings(std::move(current));
    rebuild();
    const WifiConnection::AttachSlotRequest req = buildAttachRequest(slotId);
    if (auto* c = wifi_->get(connectionId)) {
        c->attachSlot(req.slotId, req.controllerType, req.hasLightbar, req.hasMotion, req.hasRumble,
                      req.touchpadMode, req.hasTriggerEffects, req.hasPlayerLeds, req.hasMic,
                      req.hasSpeaker, req.hasHapticAudio, req.hasExtendedButtons);
    }
}

void ConnectionHub::bindBatch(const QStringList& slotIds, const QString& connectionId) {
    if (slotIds.isEmpty()) { return; }
    if (slotIds.size() == 1) {
        bind(slotIds.first(), connectionId);
        return;
    }
    QHash<QString, QString> current = bindings_;
    std::vector<WifiConnection::AttachSlotRequest> requests;
    requests.reserve(static_cast<std::size_t>(slotIds.size()));
    for (const QString& slotId : slotIds) {
        const QString previousConnectionId = current.value(slotId);
        if (!previousConnectionId.isEmpty() && previousConnectionId != connectionId) {
            if (auto* prevConn = wifi_->get(previousConnectionId)) { prevConn->detachSlot(slotId); }
        }
        current.insert(slotId, connectionId);
        requests.push_back(buildAttachRequest(slotId));
    }
    publishBindings(std::move(current));
    rebuild();
    if (auto* c = wifi_->get(connectionId)) { c->attachSlotsBatch(requests); }
}

void ConnectionHub::unbind(const QString& slotId) {
    if (!bindings_.contains(slotId)) { return; }
    QHash<QString, QString> remaining = bindings_;
    const auto cid = remaining.take(slotId);
    publishBindings(std::move(remaining));
    if (auto* c = wifi_->get(cid)) { c->detachSlot(slotId); }
    rebuild();
}

std::optional<models::ConnectionSummary>
ConnectionHub::boundConnection(const QString& slotId) const {
    const auto cid = bindings_.value(slotId);
    if (cid.isEmpty()) { return std::nullopt; }
    return summary(cid);
}

} // namespace dish::net
