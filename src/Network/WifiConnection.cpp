// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "WifiConnection.h"

#include "core/reducer/Reconcile.h"

#include <QDateTime>
#include <QSignalBlocker>

#include <algorithm>
#include <bit>
#include <cmath>

namespace dish::net {

namespace {

// What every descriptor advertises. CAP_RUMBLE, CAP_MOTION, CAP_LIGHTBAR and
// the protocol-2 CAP_TRIGGER_EFFECTS / CAP_PLAYER_LEDS are folded in
// per-controller instead: motion from the slot's own hardware, and every
// actuator from the path that would carry it (core/reducer/FeedbackRouting.h).
constexpr std::uint16_t kBaseCaps = SatelliteClient::kCapAnalogTriggers;

} // namespace

WifiConnection::WifiConnection(QString id, models::DiscoveredServer server, QObject* parent)
    : QObject(parent), id_(std::move(id)), server_(std::move(server)) {}

WifiConnection::~WifiConnection() {
    // The teardown is what matters here; the announcement never does. Emitting
    // `changed` from a destructor invites every listener to call straight back
    // into an object that is already half-gone, and at app exit their own
    // collaborators may be gone too: ~WifiConnectionManager runs from
    // ~QObject's deleteChildren, i.e. AFTER every AppModel member — including
    // the ConnectionStore that ConnectionHub::rebuild() reads through when it
    // hears poolChanged. That was an access violation on every exit.
    //
    // The manager's own teardown loop blocks the signal case by case, but it
    // only sees the connections still in its map: a forget() has already
    // `take`n its connection out and left it on deleteLater, and any future
    // caller could do the same. Blocking here covers the whole class, at the
    // one place that knows the object is dying.
    const QSignalBlocker block(this);
    markDisconnected();
}

void WifiConnection::updateServer(const models::DiscoveredServer& s) {
    server_ = s;
    emit changed();
}

void WifiConnection::markConnecting() {
    if (state_ == SessionState::Live) { return; }
    if (state_ == SessionState::Faltering) { teardownClient(); }
    probedBackendAvailable_.reset();
    applyReportedBackendUnavailable_ = false;
    state_ = SessionState::Linking;
    emit changed();
}

models::ControllerDescriptor WifiConnection::descriptorOf(const SlotBinding& b) const {
    models::ControllerDescriptor d;
    d.ctrlIdx = b.controllerIndex;
    d.type = static_cast<std::uint8_t>(b.controllerType);
    std::uint16_t caps = kBaseCaps;
    caps = SatelliteClient::withRumbleCapability(caps, b.hasRumble);
    caps = SatelliteClient::withMotionCapability(caps, b.hasMotion);
    caps = SatelliteClient::withLightbarCapability(caps, b.hasLightbar);
    caps = SatelliteClient::withTriggerEffectsCapability(caps, b.hasTriggerEffects);
    caps = SatelliteClient::withPlayerLedsCapability(caps, b.hasPlayerLeds);
    caps = SatelliteClient::withMicCapability(caps, b.hasMic);
    caps = SatelliteClient::withSpeakerCapability(caps, b.hasSpeaker);
    caps = SatelliteClient::withHapticAudioCapability(caps, b.hasHapticAudio);
    caps = SatelliteClient::withExtendedButtonsCapability(caps, b.hasExtendedButtons);
    d.caps = caps;
    d.touchpadMode = b.touchpadMode;
    return d;
}

int WifiConnection::lowestFreeIndex() const {
    int i = 0;
    for (;;) {
        bool taken = false;
        for (const auto& [slotId, b] : slots_) {
            if (b.controllerIndex == i) {
                taken = true;
                break;
            }
        }
        if (!taken) { return i; }
        ++i;
    }
}

void WifiConnection::retireClient(std::shared_ptr<SatelliteClient> client) {
    if (!client) { return; }
    if (reaper_) {
        reaper_->retire(std::move(client));
        return;
    }
    client->closeSocket();
}

void WifiConnection::teardownClient() {
    if (aliveTimer_ != nullptr) {
        aliveTimer_->stop();
        aliveTimer_->deleteLater();
        aliveTimer_ = nullptr;
    }
    retireClient(clientRef_.exchange(nullptr));
    connectionId_.reset();
    lastAppliedEpoch_ = -1;
    mouseControlGranted_ = false;
    mouseControlDenyReason_.clear();
    const bool hadScreenGrant = screenGrant_ != models::ScreenGrant::notAsked();
    screenGrant_ = models::ScreenGrant::notAsked();
    clientScreenEpoch_ = 0;
    serverScreenEpoch_.reset();
    totalActiveControllers_ = 0;
    activeBitmap_.reset();
    otherSlots_ = 0;
    pointerRefused_ = false;
    ackBackendAvailable_ = -1;
    probedBackendAvailable_.reset();
    applyReportedBackendUnavailable_ = false;
    // Session-scoped, so a reconnect must not show the old figure. Every teardown
    // path emits changed() right after, so no telemetryChanged is needed.
    latencyTenthsMs_ = 0;
    latencySamples_ = 0;
    rekeyRequested_ = false;
    resetHostControllerAudio();
    // A dropped session leaves no virtual pads applied, so streams must gate off
    // until the next PUT re-applies them.
    for (auto& [slotId, b] : slots_) {
        b.registered = false;
        b.lastApply.reset();
    }
    if (hadScreenGrant) { emit screenGrantChanged(); }
}

void WifiConnection::markConnected(const std::shared_ptr<SatelliteClient>& client,
                                   const QString& connectionId, int epoch, bool mouseControlGranted,
                                   std::function<void()> onDead,
                                   std::function<void(std::uint8_t)> onClose,
                                   std::function<void()> onReconcile,
                                   std::function<void()> onRekey) {
    if (state_ != SessionState::Linking) { return; }
    retireClient(clientRef_.exchange(client));
    connectionId_ = connectionId;
    lastAppliedEpoch_ = epoch;
    mouseControlGranted_ = mouseControlGranted;
    state_ = SessionState::Live;
    onDead_ = std::move(onDead);
    onClose_ = std::move(onClose);
    onReconcile_ = std::move(onReconcile);
    onRekey_ = std::move(onRekey);
    rekeyRequested_ = false;

    if (rumbleHandler_) { client->setRumbleHandler(rumbleHandler_); }
    if (lightbarHandler_) { client->setLightbarHandler(lightbarHandler_); }
    if (triggerEffectsHandler_) { client->setTriggerEffectsHandler(triggerEffectsHandler_); }
    if (playerLedsHandler_) { client->setPlayerLedsHandler(playerLedsHandler_); }
    if (speakerAudioHandler_) { client->setSpeakerAudioHandler(speakerAudioHandler_); }
    if (hapticAudioHandler_) { client->setHapticAudioHandler(hapticAudioHandler_); }
    if (micLedHandler_) { client->setMicLedHandler(micLedHandler_); }
    // Rumble and lightbar may fire on the receive thread because they only hand
    // off to the SDL bridge's own queue. Close-notify and the ack reconcile drive
    // the session FSM and REST, so they are polled by the main-thread alive timer
    // off the client's atomics rather than pushed from that thread.
    client->startReceiveLoop();
    client->startHeartbeat();

    if (aliveTimer_ != nullptr) {
        aliveTimer_->stop();
        aliveTimer_->deleteLater();
    }
    aliveTimer_ = new QTimer(this);
    aliveTimer_->setInterval(1000);
    QObject::connect(aliveTimer_, &QTimer::timeout, this, &WifiConnection::onAliveTick);
    aliveTimer_->start();
    emit changed();
}

// Rounded to the display precision so sub-jitter median moves do not re-emit.
void WifiConnection::publishLatency(const SatelliteClient& c) {
    const auto latency = c.latencySnapshot();
    const long tenths = latency.samples > 0 ? std::lround(latency.oneWayMs * 10.0) : 0;
    if (tenths == latencyTenthsMs_ && latency.samples == latencySamples_) { return; }
    latencyTenthsMs_ = tenths;
    latencySamples_ = latency.samples;
    emit telemetryChanged();
}

// True when the session is over and the tick ends here. Both arms are terminal immediately: the
// session is already gone server-side, so there is nothing to wait out.
bool WifiConnection::reportedGone(const SatelliteClient& c) {
    const std::int32_t closeReason = c.sessionCloseReason();
    if (closeReason >= 0) {
        const auto cb = onClose_;
        if (cb) { cb(static_cast<std::uint8_t>(closeReason)); }
        return true;
    }
    if (c.isAlive()) { return false; }
    const auto cb = onDead_;
    if (cb) { cb(); }
    return true;
}

// Flips only between the two steady states; Linking and Stale keep their own owners. Recovers to
// Live the moment an ack lands.
void WifiConnection::applySteadyState(const SatelliteClient& c) {
    const bool faltering = c.missedAcks() >= SatelliteClient::kHeartbeatMissNotResponding;
    const SessionState steady = faltering ? SessionState::Faltering : SessionState::Live;
    if (state_ != SessionState::Live && state_ != SessionState::Faltering) { return; }
    if (state_ == steady) { return; }
    state_ = steady;
    emit changed();
}

// Re-key ahead of counter exhaustion. A session that exhausts anyway goes silent in
// SatelliteClient and heals via the death-retry re-PUT. The flag is cleared once the counter is
// back below the line, so a session that re-keys can re-key again.
void WifiConnection::maybeRequestRekey(const SatelliteClient& c) {
    if (!reducer::counterNeedsRepush(c.sendCounter())) {
        rekeyRequested_ = false;
        return;
    }
    if (rekeyRequested_ || !onRekey_) { return; }
    rekeyRequested_ = true;
    onRekey_();
}

void WifiConnection::setMaxControllers(int maxControllers) {
    const int clamped = std::clamp(maxControllers, 1, 16);
    if (maxControllers_ == clamped) { return; }
    maxControllers_ = clamped;
    emit telemetryChanged();
}

void WifiConnection::setMouseControlGrant(bool granted, const QString& denyReason) {
    if (mouseControlGranted_ == granted && mouseControlDenyReason_ == denyReason) { return; }
    mouseControlGranted_ = granted;
    mouseControlDenyReason_ = denyReason;
    emit telemetryChanged();
}

void WifiConnection::setScreenGrant(const models::ScreenGrant& grant) {
    const bool changedGrant = screenGrant_ != grant;
    screenGrant_ = grant;
    if (!grant.granted) {
        clientScreenEpoch_ = 0;
        serverScreenEpoch_.reset();
    }
    if (const auto c = clientRef_.get()) { c->setScreenEpoch(grant.granted, clientScreenEpoch_); }
    if (changedGrant) {
        emit screenGrantChanged();
        emit telemetryChanged();
    }
}

bool WifiConnection::adoptScreenGrantView(const models::HostFeatureGrant& viewGrant, bool present) {
    if (!screenGrant_.asked) { return false; }
    const models::ScreenGrant next = models::ScreenGrant::fromAnswer(true, viewGrant, present);
    if (next == screenGrant_) { return false; }
    setScreenGrant(next);
    return true;
}

void WifiConnection::setClientScreenEpoch(std::uint32_t screenEpoch) {
    clientScreenEpoch_ = screenEpoch;
    if (const auto c = clientRef_.get()) {
        c->setScreenEpoch(screenGrant_.granted, clientScreenEpoch_);
    }
}

void WifiConnection::setLastCapabilities(const models::CapabilitiesDto& caps) {
    lastCapabilities_ = caps;
    probedBackendAvailable_ = caps.driverAvailable();
    if (caps.maxControllers > 0) { maxControllers_ = std::clamp(caps.maxControllers, 1, 16); }
    emit telemetryChanged();
}

void WifiConnection::clearCachedCapabilities() {
    const int defaultLimit = models::CapabilitiesDto{}.maxControllers;
    const bool hadMetadata = lastCapabilities_.has_value() || maxControllers_ != defaultLimit;
    const bool hadVerdict = capabilitiesBackendAvailable().has_value();
    lastCapabilities_.reset();
    maxControllers_ = defaultLimit;
    probedBackendAvailable_.reset();
    applyReportedBackendUnavailable_ = false;
    if (hadMetadata || hadVerdict) { emit telemetryChanged(); }
}

std::optional<bool> WifiConnection::capabilitiesBackendAvailable() const {
    if (applyReportedBackendUnavailable_) { return false; }
    return probedBackendAvailable_;
}

QString WifiConnection::mouseControlStateToken() const {
    if (mouseControlGranted_) { return QStringLiteral("granted"); }
    if (mouseControlDenyReason_ ==
        QLatin1String(proto::kHostDenyDisabledByHost.data(),
                      static_cast<qsizetype>(proto::kHostDenyDisabledByHost.size()))) {
        return QStringLiteral("disabledByHost");
    }
    if (mouseControlDenyReason_ ==
        QLatin1String(proto::kHostDenyNotSupported.data(),
                      static_cast<qsizetype>(proto::kHostDenyNotSupported.size()))) {
        return QStringLiteral("notSupported");
    }
    if (lastCapabilities_.has_value() && lastCapabilities_->hasHostBlock &&
        !lastCapabilities_->hostMouseControl.supported) {
        return QStringLiteral("notSupported");
    }
    return {};
}

int WifiConnection::yourSlots() const {
    if (activeBitmap_) { return std::popcount(*activeBitmap_); }
    int registered = 0;
    for (const auto& [slotId, b] : slots_) {
        if (b.registered) { ++registered; }
    }
    return registered;
}

void WifiConnection::applySessionEvent(const reducer::SessionEvent& event) {
    const auto reduced = reducer::reduce(sessionModel_, event);
    const reducer::SessionModel next = reduced.next.value_or(reducer::SessionModel{});
    if (next == sessionModel_) { return; }
    sessionModel_ = next;
    if (sessionModel_.phase == reducer::SessionPhase::Live) {
        retryDeadlineMs_ = 0;
        lastCloseReason_.clear();
    }
    emit telemetryChanged();
}

void WifiConnection::setRetryDeadlineMs(qint64 deadlineMs) {
    if (retryDeadlineMs_ == deadlineMs) { return; }
    retryDeadlineMs_ = deadlineMs;
    emit telemetryChanged();
}

int WifiConnection::retryCountdownSec() const {
    if (retryDeadlineMs_ <= 0) { return 0; }
    const qint64 remainingMs = retryDeadlineMs_ - QDateTime::currentMSecsSinceEpoch();
    if (remainingMs <= 0) { return 0; }
    return static_cast<int>((remainingMs + 999) / 1000);
}

QString WifiConnection::sessionFailureToken() const {
    if (!sessionModel_.failure.has_value()) { return {}; }
    switch (*sessionModel_.failure) {
    case reducer::SessionFailure::ServerShuttingDown:
        return QStringLiteral("busy");
    case reducer::SessionFailure::IdentityChanged:
        return QStringLiteral("identityChanged");
    case reducer::SessionFailure::AuthRejected:
        return QStringLiteral("authRejected");
    case reducer::SessionFailure::VersionMismatch:
        return QStringLiteral("versionMismatch");
    case reducer::SessionFailure::Declined:
        return QStringLiteral("declined");
    case reducer::SessionFailure::ServerError:
    case reducer::SessionFailure::Unreachable:
        return QStringLiteral("unreachable");
    }
    return {};
}

void WifiConnection::setLastCloseReason(const QString& reason) {
    if (lastCloseReason_ == reason) { return; }
    lastCloseReason_ = reason;
    emit telemetryChanged();
}

void WifiConnection::applyPairingEvent(const reducer::PairEvent& event) {
    const auto next = reducer::reducePairing(pairingState_, event);
    if (next == pairingState_) { return; }
    pairingState_ = next;
    emit telemetryChanged();
}

void WifiConnection::publishAckTelemetry(const SatelliteClient& c) {
    const auto ack = c.latestHeartbeatAck();
    const int totalActive = ack.has_value() ? static_cast<int>(ack->totalActiveControllers) : 0;
    const auto bitmap = ack ? std::optional{ack->activeBitmap} : std::nullopt;
    const int nextOther = proto::computeOtherSlots(totalActive, bitmap.value_or(0));
    const bool nextRefused = c.pointerRefused();
    const std::int8_t nextAckBackend =
        ack.has_value() ? static_cast<std::int8_t>(ack->backendAvailable ? 1 : 0) : -1;
    if (totalActive == totalActiveControllers_ && bitmap == activeBitmap_ &&
        nextOther == otherSlots_ && nextRefused == pointerRefused_ &&
        nextAckBackend == ackBackendAvailable_) {
        return;
    }
    totalActiveControllers_ = totalActive;
    activeBitmap_ = bitmap;
    otherSlots_ = nextOther;
    pointerRefused_ = nextRefused;
    ackBackendAvailable_ = nextAckBackend;
    emit telemetryChanged();
}

void WifiConnection::onAliveTick() {
    const auto c = clientRef_.get();
    if (!c) { return; }

    publishLatency(*c);
    publishAckTelemetry(*c);
    if (const auto screenEp = c->latestScreenEpoch();
        screenEp.has_value() && serverScreenEpoch_ != screenEp) {
        serverScreenEpoch_ = screenEp;
        emit screenEpochChanged(*screenEp);
    }
    if (reportedGone(*c)) { return; }
    applySteadyState(*c);
    // A nudge only: the manager does the GET-then-rePUT solely when epoch or bitmap actually
    // diverged.
    const auto cb = onReconcile_;
    if (cb) { cb(); }
    maybeRequestRekey(*c);
}

void WifiConnection::markDisconnected() {
    auto existing = clientRef_.get();
    if (state_ == SessionState::Idle && !existing) { return; }
    teardownClient();
    state_ = SessionState::Idle;
    emit changed();
}

void WifiConnection::markStale() {
    auto existing = clientRef_.get();
    if (state_ == SessionState::Stale && !existing) { return; }
    teardownClient();
    state_ = SessionState::Stale;
    emit changed();
}

void WifiConnection::attachSlot(const QString& slotId, int controllerType, bool hasLightbar,
                                bool hasMotion, bool hasRumble, std::uint8_t touchpadMode,
                                bool hasTriggerEffects, bool hasPlayerLeds, bool hasMic,
                                bool hasSpeaker, bool hasHapticAudio, bool hasExtendedButtons) {
    auto it = slots_.find(slotId);
    if (it == slots_.end()) {
        SlotBinding b;
        b.controllerIndex = lowestFreeIndex();
        b.controllerType = controllerType;
        b.hasLightbar = hasLightbar;
        b.hasMotion = hasMotion;
        b.hasRumble = hasRumble;
        b.hasTriggerEffects = hasTriggerEffects;
        b.hasPlayerLeds = hasPlayerLeds;
        b.hasMic = hasMic;
        b.hasSpeaker = hasSpeaker;
        b.hasHapticAudio = hasHapticAudio;
        b.hasExtendedButtons = hasExtendedButtons;
        b.touchpadMode = touchpadMode;
        b.registered = false;
        slots_.emplace(slotId, b);
        boundSlotId_ = slotId;
        if (state_ == SessionState::Live) { emit slotChanged(slotId); }
    } else {
        const bool changed =
            it->second.controllerType != controllerType || it->second.hasLightbar != hasLightbar ||
            it->second.hasMotion != hasMotion || it->second.hasRumble != hasRumble ||
            it->second.touchpadMode != touchpadMode ||
            it->second.hasTriggerEffects != hasTriggerEffects ||
            it->second.hasPlayerLeds != hasPlayerLeds || it->second.hasMic != hasMic ||
            it->second.hasSpeaker != hasSpeaker || it->second.hasHapticAudio != hasHapticAudio ||
            it->second.hasExtendedButtons != hasExtendedButtons;
        it->second.controllerType = controllerType;
        it->second.hasLightbar = hasLightbar;
        it->second.hasMotion = hasMotion;
        it->second.hasRumble = hasRumble;
        it->second.hasTriggerEffects = hasTriggerEffects;
        it->second.hasPlayerLeds = hasPlayerLeds;
        it->second.hasMic = hasMic;
        it->second.hasSpeaker = hasSpeaker;
        it->second.hasHapticAudio = hasHapticAudio;
        it->second.hasExtendedButtons = hasExtendedButtons;
        it->second.touchpadMode = touchpadMode;
        const auto& prior = it->second.lastApply;
        const bool retry = prior.has_value() && !prior->ok();
        if (changed || retry) {
            it->second.lastApply.reset();
            if (state_ == SessionState::Live) { emit slotChanged(slotId); }
        }
    }
    emit changed();
}

void WifiConnection::attachSlotsBatch(const std::vector<AttachSlotRequest>& requests) {
    if (requests.empty()) { return; }
    bool anyLiveSyncNeeded = false;
    for (const auto& req : requests) {
        auto it = slots_.find(req.slotId);
        if (it == slots_.end()) {
            SlotBinding b;
            b.controllerIndex = lowestFreeIndex();
            b.controllerType = req.controllerType;
            b.hasLightbar = req.hasLightbar;
            b.hasMotion = req.hasMotion;
            b.hasRumble = req.hasRumble;
            b.hasTriggerEffects = req.hasTriggerEffects;
            b.hasPlayerLeds = req.hasPlayerLeds;
            b.hasMic = req.hasMic;
            b.hasSpeaker = req.hasSpeaker;
            b.hasHapticAudio = req.hasHapticAudio;
            b.hasExtendedButtons = req.hasExtendedButtons;
            b.touchpadMode = req.touchpadMode;
            b.registered = false;
            slots_.emplace(req.slotId, b);
            boundSlotId_ = req.slotId;
            anyLiveSyncNeeded = true;
        } else {
            const bool changed =
                it->second.controllerType != req.controllerType ||
                it->second.hasLightbar != req.hasLightbar ||
                it->second.hasMotion != req.hasMotion || it->second.hasRumble != req.hasRumble ||
                it->second.touchpadMode != req.touchpadMode ||
                it->second.hasTriggerEffects != req.hasTriggerEffects ||
                it->second.hasPlayerLeds != req.hasPlayerLeds || it->second.hasMic != req.hasMic ||
                it->second.hasSpeaker != req.hasSpeaker ||
                it->second.hasHapticAudio != req.hasHapticAudio ||
                it->second.hasExtendedButtons != req.hasExtendedButtons;
            it->second.controllerType = req.controllerType;
            it->second.hasLightbar = req.hasLightbar;
            it->second.hasMotion = req.hasMotion;
            it->second.hasRumble = req.hasRumble;
            it->second.hasTriggerEffects = req.hasTriggerEffects;
            it->second.hasPlayerLeds = req.hasPlayerLeds;
            it->second.hasMic = req.hasMic;
            it->second.hasSpeaker = req.hasSpeaker;
            it->second.hasHapticAudio = req.hasHapticAudio;
            it->second.hasExtendedButtons = req.hasExtendedButtons;
            it->second.touchpadMode = req.touchpadMode;
            const auto& prior = it->second.lastApply;
            const bool retry = prior.has_value() && !prior->ok();
            if (changed || retry) {
                it->second.lastApply.reset();
                anyLiveSyncNeeded = true;
            }
        }
    }
    if (state_ == SessionState::Live && anyLiveSyncNeeded) {
        if (requests.size() == 1U) {
            emit slotChanged(requests.front().slotId);
        } else {
            emit slotsBatchChanged();
        }
    }
    emit changed();
}

void WifiConnection::detachSlot() {
    if (!boundSlotId_.has_value()) { return; }
    detachSlot(*boundSlotId_);
}

void WifiConnection::detachSlot(const QString& slotId) {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return; }
    const SlotBinding removed = it->second;
    slots_.erase(it);
    if (boundSlotId_.has_value() && *boundSlotId_ == slotId) {
        if (slots_.empty()) {
            boundSlotId_.reset();
        } else {
            boundSlotId_ = slots_.begin()->first;
        }
    }
    // The session itself lives on; a zero-controller session is valid.
    if (state_ == SessionState::Live && removed.registered) {
        emit slotRemoved(removed.controllerIndex);
    }
    emit changed();
}

std::optional<int> WifiConnection::controllerIndexFor(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return std::nullopt; }
    return it->second.controllerIndex;
}

std::optional<models::ControllerDescriptor>
WifiConnection::descriptorFor(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return std::nullopt; }
    return descriptorOf(it->second);
}

std::optional<std::uint8_t> WifiConnection::slotApplyResult(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end()) { return std::nullopt; }
    const auto& reply = it->second.lastApply;
    if (!reply.has_value()) { return std::nullopt; }
    return reply->resultCode;
}

QList<models::ControllerDescriptor> WifiConnection::desiredDescriptors() const {
    QList<models::ControllerDescriptor> out;
    for (const auto& [slotId, b] : slots_) { out.append(descriptorOf(b)); }
    return out;
}

QString WifiConnection::slotIdForIndex(int ctrlIdx) const {
    for (const auto& [slotId, b] : slots_) {
        if (b.controllerIndex == ctrlIdx) { return slotId; }
    }
    return {};
}

bool WifiConnection::wantsMouseControl() const {
    for (const auto& [slotId, b] : slots_) {
        if (b.touchpadMode == proto::kTouchpadModeMouse) { return true; }
    }
    return false;
}

void WifiConnection::applyResults(const QList<models::ControllerApplyDto>& results) {
    if (results.isEmpty()) { return; }
    std::map<int, const models::ControllerApplyDto*> byIdx;
    bool sawBackendUnavailable = false;
    bool sawLiveSlot = false;
    for (const auto& r : results) {
        byIdx[r.ctrlIdx] = &r;
        if (r.resultCode == proto::kApplyBackendUnavailable) { sawBackendUnavailable = true; }
        if (r.slotIsLive()) { sawLiveSlot = true; }
    }
    if (sawBackendUnavailable) {
        applyReportedBackendUnavailable_ = true;
    } else if (sawLiveSlot) {
        applyReportedBackendUnavailable_ = false;
        if (probedBackendAvailable_.has_value() && !*probedBackendAvailable_) {
            probedBackendAvailable_ = true;
        }
    }
    QList<models::ControllerApplyDto> failures;
    for (auto& [slotId, b] : slots_) {
        const auto it = byIdx.find(b.controllerIndex);
        if (it == byIdx.end()) { continue; }
        const auto& r = *it->second;
        // A failed replug keeps the previous pad alive, so streams keep flowing
        // rather than killing a working pad over a type the driver could not
        // switch to.
        b.registered = r.slotIsLive();
        b.lastApply = r;
        if (!r.ok()) { failures.append(r); }
    }
    emit changed();
    for (const auto& f : failures) {
        emit errorOccurred(QStringLiteral("Controller #%1: %2").arg(f.ctrlIdx).arg(f.result));
    }
}

std::vector<WifiConnection::SlotReport> WifiConnection::slotReports() const {
    std::vector<SlotReport> reports;
    reports.reserve(slots_.size());
    for (const auto& [slotId, b] : slots_) {
        const auto& reply = b.lastApply;
        const std::optional<int> type =
            reply ? std::optional<int>(reply->appliedType) : std::nullopt;
        const auto result = reply ? reply->result : QString();
        reports.push_back(
            SlotReport{slotId, b.controllerIndex, b.controllerType, type, result, b.touchpadMode});
    }
    return reports;
}

std::uint16_t WifiConnection::registeredBitmap() const {
    std::vector<reducer::DesiredSlot> reg;
    for (const auto& [slotId, b] : slots_) {
        if (b.registered) {
            reg.push_back({static_cast<std::uint8_t>(b.controllerIndex),
                           static_cast<std::uint8_t>(b.controllerType)});
        }
    }
    return reducer::expectedBitmap(reg);
}

bool WifiConnection::matchesAppliedView(const models::SessionViewDto& view) const {
    std::vector<reducer::DesiredSlot> desired;
    desired.reserve(slots_.size());
    for (const auto& [slotId, b] : slots_) {
        desired.push_back({static_cast<std::uint8_t>(b.controllerIndex),
                           static_cast<std::uint8_t>(b.controllerType), b.touchpadMode});
    }
    std::vector<reducer::AppliedSlot> applied;
    for (const auto& c : view.controllers) {
        reducer::AppliedSlot a{static_cast<std::uint8_t>(c.ctrlIdx),
                               static_cast<std::uint8_t>(c.appliedType), c.active, std::nullopt};
        // An empty mode string means the server does not report it; skip the mode
        // arm rather than forcing a pointless re-PUT.
        if (!c.touchpadMode.isEmpty()) {
            a.touchpadMode = proto::touchpadModeFromName(c.touchpadMode.toStdString());
        }
        applied.push_back(a);
    }
    // The grant is applied state too. Since the server computes it only at
    // session PUT, a slot toggled to mouse mid-session leaves wants != granted,
    // and the converge re-PUT is what heals it.
    const bool mouseMatch = view.mouseControl.granted == wantsMouseControl();
    return reducer::appliedMatchesDesired(desired, applied, mouseMatch);
}

std::optional<WifiConnection::SendTarget> WifiConnection::sendTarget() const {
    if (!boundSlotId_.has_value()) { return std::nullopt; }
    return sendTarget(*boundSlotId_);
}

std::optional<WifiConnection::SendTarget> WifiConnection::sendTarget(const QString& slotId) const {
    const auto it = slots_.find(slotId);
    if (it == slots_.end() || !it->second.registered) { return std::nullopt; }
    auto client = clientRef_.get();
    if (!client) { return std::nullopt; }
    return SendTarget{std::move(client), it->second.controllerIndex};
}

void WifiConnection::setRumbleHandler(RumbleHandler handler) {
    rumbleHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setRumbleHandler(rumbleHandler_); }
}

void WifiConnection::setLightbarHandler(LightbarHandler handler) {
    lightbarHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setLightbarHandler(lightbarHandler_); }
}

void WifiConnection::setTriggerEffectsHandler(TriggerEffectsHandler handler) {
    triggerEffectsHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setTriggerEffectsHandler(triggerEffectsHandler_); }
}

void WifiConnection::setPlayerLedsHandler(PlayerLedsHandler handler) {
    playerLedsHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setPlayerLedsHandler(playerLedsHandler_); }
}

void WifiConnection::setSpeakerAudioHandler(SpeakerAudioHandler handler) {
    speakerAudioHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setSpeakerAudioHandler(speakerAudioHandler_); }
}

void WifiConnection::setHapticAudioHandler(HapticAudioHandler handler) {
    hapticAudioHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setHapticAudioHandler(hapticAudioHandler_); }
}

void WifiConnection::setMicLedHandler(MicLedHandler handler) {
    micLedHandler_ = std::move(handler);
    if (auto c = clientRef_.get()) { c->setMicLedHandler(micLedHandler_); }
}

void WifiConnection::setHostControllerAudio(bool mic, bool speaker, bool hapticAudio) {
    if (hostMic_ == mic && hostSpeaker_ == speaker && hostHapticAudio_ == hapticAudio) { return; }
    hostMic_ = mic;
    hostSpeaker_ = speaker;
    hostHapticAudio_ = hapticAudio;
    // The descriptor's audio caps are folded from it, so the bound slots re-fold; the capability
    // table's host layer reads it too, so the rows re-render.
    emit hostControllerAudioChanged();
    emit changed();
}

// Session state, so the next session starts from the conservative "no audio" answer and waits for
// its own probe. A grant that stood is a move like any other: the bound slots re-fold now, so the
// next session's opening PUT carries no cap the host may have withdrawn meanwhile.
void WifiConnection::resetHostControllerAudio() {
    const bool wasGranting = hostMic_ || hostSpeaker_ || hostHapticAudio_;
    hostMic_ = false;
    hostSpeaker_ = false;
    hostHapticAudio_ = false;
    if (wasGranting) { emit hostControllerAudioChanged(); }
}

} // namespace dish::net
