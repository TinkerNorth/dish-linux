// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "Network/ClientReaper.h"
#include "SatelliteClient.h"
#include "core/reducer/PairingMachine.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/SatelliteLinkState.h"
#include "core/reducer/SatelliteSessionMachine.h"
#include "architecture/TrackedMutex.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <mutex>
#include <optional>
#include <vector>
#include <cstdint>

namespace dish::net {

// Wire-level session state, distinct from the UI-facing models::LinkState, which
// folds pairing and discovery in on top of this.
//
// - Idle       — no live session, paired or not.
// - Linking    — session PUT / auth handshake in flight.
// - Live       — UDP socket open, heartbeat acks flowing.
// - Faltering  — live but past the miss threshold and short of the death one.
// - Stale      — no session, and no scan brings one: a silent attempt failed and
//                the retry curve has the next one, or the satellite refused the
//                key and only a pairing can. WifiConnectionManager::trust says
//                which; this state does not mean "needs pairing".
enum class SessionState : std::uint8_t { Idle, Linking, Live, Faltering, Stale };

constexpr reducer::SessionPresence presenceOf(SessionState state) {
    switch (state) {
    case SessionState::Linking:
        return reducer::SessionPresence::Linking;
    case SessionState::Live:
        return reducer::SessionPresence::Live;
    case SessionState::Faltering:
        return reducer::SessionPresence::Faltering;
    case SessionState::Idle:
    case SessionState::Stale:
        break;
    }
    return reducer::SessionPresence::Idle;
}

// The session's live client, on the Qt main thread. The hot threads hold theirs through
// SlotRouter's published table.
class ClientRef {
  public:
    std::shared_ptr<SatelliteClient> get() const {
        std::lock_guard<thread::TrackedMutex> lock(mtx_);
        return value_;
    }
    // The client this replaces is released after the lock: its destructor joins the session's
    // heartbeat and receive threads, and a report on another thread would wait out both joins.
    void set(std::shared_ptr<SatelliteClient> v) {
        const std::shared_ptr<SatelliteClient> replaced = exchange(std::move(v));
    }
    // set, handing the replaced client to the caller to close where it chooses.
    std::shared_ptr<SatelliteClient> exchange(std::shared_ptr<SatelliteClient> v) {
        std::lock_guard<thread::TrackedMutex> lock(mtx_);
        return std::exchange(value_, std::move(v));
    }

  private:
    mutable thread::TrackedMutex mtx_{"wifi.client"};
    std::shared_ptr<SatelliteClient> value_;
};

// One live or potential WiFi session to a satellite. Slots are declarative: this
// holds the desired descriptor per slot plus the applied state the satellite last
// confirmed. Topology rides REST only, never UDP.
class WifiConnection : public QObject {
    Q_OBJECT
  public:
    static QString idFor(const models::DiscoveredServer& s) { return s.id(); }

    WifiConnection(QString id, models::DiscoveredServer server, QObject* parent = nullptr);
    ~WifiConnection() override;

    QString id() const { return id_; }
    const models::DiscoveredServer& server() const { return server_; }
    SessionState state() const { return state_; }
    std::optional<QString> connectionId() const { return connectionId_; }
    std::optional<QString> boundSlotId() const { return boundSlotId_; }
    std::shared_ptr<SatelliteClient> client() const { return clientRef_.get(); }

    // Where the bound slot's reports go right now: the live client and the slot's controller
    // index. Empty while no slot is bound and registered or no link is open. GUI thread.
    struct SendTarget {
        std::shared_ptr<SatelliteClient> client;
        int controllerIndex = 0;
    };
    std::optional<SendTarget> sendTarget() const;
    std::optional<SendTarget> sendTarget(const QString& slotId) const;

    // Rounded to the 0.1 ms display precision. 0 / 0 with no live session or an
    // unseeded window, and zeroed on teardown so a dead row shows no figure.
    double latencyOneWayMs() const { return static_cast<double>(latencyTenthsMs_) / 10.0; }
    int latencySamples() const { return latencySamples_; }

    // What the heartbeat-ack epoch is compared against. -1 until the first PUT.
    int lastAppliedEpoch() const { return lastAppliedEpoch_; }
    void adoptEpoch(int epoch) { lastAppliedEpoch_ = epoch; }
    // The server computes this grant only at session PUT, never per controller.
    bool mouseControlGranted() const { return mouseControlGranted_; }
    QString mouseControlDenyReason() const { return mouseControlDenyReason_; }
    QString mouseControlStateToken() const;
    int maxControllers() const { return maxControllers_; }
    void setMaxControllers(int maxControllers);
    void setMouseControlGrant(bool granted, const QString& denyReason);
    // Protocol 6 screen grant & epoch state, main-thread only.
    const models::ScreenGrant& screenGrant() const { return screenGrant_; }
    bool screenGranted() const { return screenGrant_.granted; }
    std::optional<QString> screenDenyReason() const { return screenGrant_.denyReason; }
    void setScreenGrant(const models::ScreenGrant& grant);
    // Adopts the reconcile view's `hostFeatures.screen` while keeping `asked`
    // sticky: a session that never asked stays NotAsked, and one that did tracks
    // the PC's switch without re-PUTting.
    bool adoptScreenGrantView(const models::HostFeatureGrant& viewGrant, bool present);
    std::uint32_t clientScreenEpoch() const { return clientScreenEpoch_; }
    void setClientScreenEpoch(std::uint32_t screenEpoch);
    std::optional<std::uint32_t> serverScreenEpoch() const { return serverScreenEpoch_; }
    int yourSlots() const;
    int otherSlots() const { return otherSlots_; }
    bool pointerRefused() const { return pointerRefused_; }

    const reducer::SessionModel& sessionModel() const { return sessionModel_; }
    void applySessionEvent(const reducer::SessionEvent& event);
    void setRetryDeadlineMs(qint64 deadlineMs);
    int retryCountdownSec() const;
    QString sessionFailureToken() const;
    QString lastCloseReasonToken() const { return lastCloseReason_; }
    void setLastCloseReason(const QString& reason);

    const reducer::PairingState& pairingState() const { return pairingState_; }
    void applyPairingEvent(const reducer::PairEvent& event);

    void updateServer(const models::DiscoveredServer& s);
    // A session still Faltering when a reconnect starts is torn down first: the new session brings
    // its own client, and the old one must not keep streaming and pinging meanwhile.
    void markConnecting();
    // Where a client this session lets go of is closed: the reaper's thread, so the GUI thread
    // never joins the client's threads. Without one the close happens in place.
    void setClientReaper(std::shared_ptr<ClientReaper> reaper) { reaper_ = std::move(reaper); }
    // Adopts the UDP tuple and applied state from a session PUT response.
    // `onRekey` fires once per approach to the send-counter threshold, not once
    // per tick. All four callbacks arrive on the main thread's alive-poll.
    void markConnected(const std::shared_ptr<SatelliteClient>& client, const QString& connectionId,
                       int epoch, bool mouseControlGranted, std::function<void()> onDead,
                       std::function<void(std::uint8_t reason)> onClose,
                       std::function<void()> onReconcile, std::function<void()> onRekey);
    void markDisconnected();
    // markDisconnected but landing in Stale, for the terminal-401, unpaired and
    // silent-retry paths.
    void markStale();

    // `registered` means the satellite confirmed the virtual pad exists. Every
    // stream is gated on it.
    struct SlotBinding {
        int controllerIndex = 0;
        int controllerType = proto::kControllerTypeXbox;
        std::uint8_t touchpadMode = proto::kTouchpadModeOff;
        bool hasLightbar = false;
        bool hasMotion = false;
        // Path-resolved at bind: the SDL probe for a Standard slot, the parser
        // family plus a live Direct claim for a synthetic one, so the satellite
        // never offers a rumble channel that cannot fire.
        bool hasRumble = false;
        // Protocol-2 actuators, Direct-path only: no framework on either
        // platform exposes an adaptive-trigger or player-LED API, so these are
        // true only while a raw-HID claim on a family that has the hardware is
        // live. The satellite sends 0x0010 / 0x0011 to nobody else.
        bool hasTriggerEffects = false;
        bool hasPlayerLeds = false;
        // Controller audio (protocol 2): the pad has a usable audio route on
        // this machine AND the user left the direction on.
        bool hasMic = false;
        bool hasSpeaker = false;
        // Protocol 3: the pad's 4-channel render endpoint is named on this
        // machine, so the haptic lanes can be played rather than reduced.
        bool hasHapticAudio = false;
        // Protocol 4: the pad sources the extended-buttons word.
        bool hasExtendedButtons = false;
        bool registered = false;
        // The previous pad can keep sending while its replacement awaits an answer.
        std::optional<models::ControllerApplyDto> lastApply;
    };

    // One slot of the session as the support report reads it: what this client asked for and
    // what the host applied.
    struct SlotReport {
        QString slotId;
        int controllerIndex = 0;
        int requestedType = proto::kControllerTypeXbox;
        std::optional<int> appliedType;
        QString applyResult;
        std::uint8_t touchpadMode = proto::kTouchpadModeOff;
    };
    std::vector<SlotReport> slotReports() const;

    // What GET /api/server/capabilities last answered for this host, kept past the session so the
    // support report can describe a host that has no diagnostics route of its own. Empty before
    // any probe was answered.
    const std::optional<models::CapabilitiesDto>& lastCapabilities() const {
        return lastCapabilities_;
    }
    void setLastCapabilities(const models::CapabilitiesDto& caps);
    // Clears both cached offline capabilities metadata and session-scoped driver availability
    // (used when a saved entry is retargeted to a new address under the same connection id).
    void clearCachedCapabilities();
    // Session-scoped driver-level backend availability from GET /api/server/capabilities,
    // overridden to false while a PUT apply in the current session has latched
    // `backendUnavailable`, and reset on teardown / reconnect so stale state never leaks across
    // sessions.
    std::optional<bool> capabilitiesBackendAvailable() const;

    // ── Protocol version, per satellite ─────────────────────────────────────
    //
    // `offered` is what the next session PUT asks for: this build's version,
    // unless a 409 named a lower ceiling that still overlaps our range, in which
    // case it sticks at that ceiling for this connection.
    //
    // `settled` is what the satellite ANSWERED with, and it is the one that
    // keys the wire frames. The two differ whenever the satellite predates
    // version negotiation: it echoes 1 whatever we offered.
    int offeredProtocolVersion() const { return offeredProtocolVersion_; }
    void setOfferedProtocolVersion(int version) { offeredProtocolVersion_ = version; }
    int settledProtocolVersion() const { return settledProtocolVersion_; }
    // True while the link works but the satellite is older than this build: a
    // soft "update for the newest features" hint, never an error.
    bool satelliteBehindProtocol() const { return satelliteBehindProtocol_; }
    void setSettledProtocolVersion(int version, bool satelliteBehind) {
        if (settledProtocolVersion_ == version && satelliteBehindProtocol_ == satelliteBehind) {
            return;
        }
        settledProtocolVersion_ = version;
        satelliteBehindProtocol_ = satelliteBehind;
        emit changed();
    }
    // The chip the connection row shows (reducer::ProtocolCompat): Unknown until
    // a session PUT has negotiated, then whatever the last negotiation said. A
    // terminal 409 leaves its Required verdict here, so a remembered satellite
    // keeps saying which end must update after the attempt has been torn down.
    reducer::ProtocolCompat protocolCompat() const { return protocolCompat_; }
    void setProtocolCompat(reducer::ProtocolCompat compat) {
        if (protocolCompat_ == compat) { return; }
        protocolCompat_ = compat;
        emit changed();
    }

    struct AttachSlotRequest {
        QString slotId;
        int controllerType = proto::kControllerTypeXbox;
        bool hasLightbar = false;
        bool hasMotion = false;
        bool hasRumble = false;
        std::uint8_t touchpadMode = proto::kTouchpadModeOff;
        bool hasTriggerEffects = false;
        bool hasPlayerLeds = false;
        bool hasMic = false;
        bool hasSpeaker = false;
        bool hasHapticAudio = false;
        bool hasExtendedButtons = false;
    };

    // The type and touchpad mode travel with the attach, so there is no
    // default-then-correct phase. While live the manager converges it via a
    // controller PUT; while idle it rides the next session PUT.
    void attachSlot(const QString& slotId, int controllerType, bool hasLightbar, bool hasMotion,
                    bool hasRumble, std::uint8_t touchpadMode = proto::kTouchpadModeOff,
                    bool hasTriggerEffects = false, bool hasPlayerLeds = false, bool hasMic = false,
                    bool hasSpeaker = false, bool hasHapticAudio = false,
                    bool hasExtendedButtons = false);
    // Attaches N slots together and emits a single slotsBatchChanged() so the
    // manager reconciles them in one declarative PUT /api/connections request.
    void attachSlotsBatch(const std::vector<AttachSlotRequest>& requests);
    void detachSlot();
    void detachSlot(const QString& slotId);

    std::optional<models::ControllerDescriptor> descriptorFor(const QString& slotId) const;
    std::optional<std::uint8_t> slotApplyResult(const QString& slotId) const;
    std::optional<int> controllerIndexFor(const QString& slotId) const;
    // The controllers[] for a session PUT.
    QList<models::ControllerDescriptor> desiredDescriptors() const;
    QString slotIdForIndex(int ctrlIdx) const;
    // Drives hostFeatures on the session PUT.
    bool wantsMouseControl() const;

    void applyResults(const QList<models::ControllerApplyDto>& results);
    // True when the caller may adopt the epoch instead of re-PUTting.
    bool matchesAppliedView(const models::SessionViewDto& view) const;
    // Registered controller indices, for comparison against the ack's bitmap.
    std::uint16_t registeredBitmap() const;

    // Held here rather than on the per-session SatelliteClient so they survive a
    // reconnect; markConnected re-installs them.
    using RumbleHandler = std::function<void(const SatelliteClient::RumbleMessage&)>;
    void setRumbleHandler(RumbleHandler handler);
    using LightbarHandler = std::function<void(const SatelliteClient::LightbarMessage&)>;
    void setLightbarHandler(LightbarHandler handler);
    // Protocol-2 return paths. Arrive only when the slot's descriptor claimed
    // the matching actuator, so a handler that never fires means the caps said
    // so, not that the satellite is silent.
    using TriggerEffectsHandler =
        std::function<void(const SatelliteClient::TriggerEffectsMessage&)>;
    void setTriggerEffectsHandler(TriggerEffectsHandler handler);
    using PlayerLedsHandler = std::function<void(const SatelliteClient::PlayerLedsMessage&)>;
    void setPlayerLedsHandler(PlayerLedsHandler handler);
    // Controller audio (protocol 2). SpeakerAudioMessage borrows the receive
    // buffer, so a handler that queues must copy before returning.
    using SpeakerAudioHandler = std::function<void(const SatelliteClient::SpeakerAudioMessage&)>;
    void setSpeakerAudioHandler(SpeakerAudioHandler handler);
    using HapticAudioHandler = std::function<void(const SatelliteClient::SpeakerAudioMessage&)>;
    void setHapticAudioHandler(HapticAudioHandler handler);
    using MicLedHandler = std::function<void(const SatelliteClient::MicLedMessage&)>;
    void setMicLedHandler(MicLedHandler handler);

    // ── The host's controller-audio verdict, per session ────────────────────
    //
    // Probed from GET /api/server/capabilities after every session PUT (the
    // manager owns the probe), because it is LIVE state: the host can flip its
    // audio switches between sessions, and a reconnect is exactly when they may
    // have moved. Conservative by construction — false until a probe says yes,
    // and reset to false with the session, so a stale yes never outlives the
    // host that gave it. Read by the capability model's host layer for the
    // mic/speaker rows (every other feature keeps its catalog-fed answer) and
    // folded into the descriptor's audio caps, which are promises the host
    // streams on alone: a move, the reset included, announces itself on
    // hostControllerAudioChanged so the bound slots re-fold and re-PUT.
    // `hapticAudio` is the host's haptics lane (protocol 3): false on a host
    // that predates it, which is also a host that never sends the stream.
    void setHostControllerAudio(bool mic, bool speaker, bool hapticAudio = false);
    bool hostMicAvailable() const { return hostMic_; }
    bool hostSpeakerAvailable() const { return hostSpeaker_; }
    bool hostHapticAudioAvailable() const { return hostHapticAudio_; }

  signals:
    void changed();
    // Kept separate from `changed` because that fans out into the hub and
    // AppModel rebuild cascade, which a 1 Hz cosmetic tick must not thrash.
    void telemetryChanged();
    // The host's controller-audio grant moved (a probe said something new, or
    // the session ended and reset it). Its own signal because `changed` fires
    // for every state transition, and only a moved grant re-folds the slots'
    // descriptors.
    void hostControllerAudioChanged();
    void screenGrantChanged();
    void screenEpochChanged(std::uint32_t screenEpoch);
    void errorOccurred(const QString& message);
    // The manager converges it via PUT /api/connections/{id}/controllers/{idx}.
    void slotChanged(const QString& slotId);
    // Batched multi-slot attach converged via one declarative PUT /api/connections.
    void slotsBatchChanged();
    // The manager removes it via DELETE the same path.
    void slotRemoved(int ctrlIdx);

  private:
    // Test-only seam to drive the alive tick without the 1 s timer.
    friend class WifiConnectionTestAccess;

    QString id_;
    models::DiscoveredServer server_;
    SessionState state_ = SessionState::Idle;
    std::optional<QString> connectionId_;
    std::optional<QString> boundSlotId_;
    int lastAppliedEpoch_ = -1;
    bool mouseControlGranted_ = false;
    QString mouseControlDenyReason_;
    models::ScreenGrant screenGrant_{};
    std::uint32_t clientScreenEpoch_ = 0;
    std::optional<std::uint32_t> serverScreenEpoch_;
    int maxControllers_ = 16;
    int totalActiveControllers_ = 0;
    std::optional<std::uint16_t> activeBitmap_;
    int otherSlots_ = 0;
    bool pointerRefused_ = false;
    std::int8_t ackBackendAvailable_ = -1;
    std::optional<bool> probedBackendAvailable_;
    bool applyReportedBackendUnavailable_ = false;
    reducer::SessionModel sessionModel_{};
    reducer::PairingState pairingState_{};
    QString lastCloseReason_;
    qint64 retryDeadlineMs_ = 0;
    // Main-thread only. In tenths of a millisecond, the display precision, so a change is an
    // integer comparison.
    long latencyTenthsMs_ = 0;
    int latencySamples_ = 0;

    // std::map, not QHash, so descriptor iteration order stays deterministic and
    // PUT bodies are reproducible.
    std::map<QString, SlotBinding> slots_;

    ClientRef clientRef_;
    std::shared_ptr<ClientReaper> reaper_;
    QTimer* aliveTimer_ = nullptr;
    // Driven from the main-thread alive-poll, never a receive-thread callback, so
    // the session FSM and REST never run off the UDP receive thread.
    std::function<void()> onDead_;
    std::function<void(std::uint8_t reason)> onClose_;
    std::function<void()> onReconcile_;
    std::function<void()> onRekey_;
    // Re-armed only once the counter drops back under the threshold, so a slow or
    // failed re-PUT is not re-requested every tick.
    bool rekeyRequested_ = false;

    int offeredProtocolVersion_ = proto::kProtocolVersion;
    int settledProtocolVersion_ = proto::kProtocolVersionMin;
    bool satelliteBehindProtocol_ = false;
    reducer::ProtocolCompat protocolCompat_ = reducer::ProtocolCompat::Unknown;

    RumbleHandler rumbleHandler_;
    LightbarHandler lightbarHandler_;
    TriggerEffectsHandler triggerEffectsHandler_;
    PlayerLedsHandler playerLedsHandler_;
    SpeakerAudioHandler speakerAudioHandler_;
    HapticAudioHandler hapticAudioHandler_;
    MicLedHandler micLedHandler_;

    // Main-thread only, like the session state around it.
    bool hostMic_ = false;
    bool hostSpeaker_ = false;
    bool hostHapticAudio_ = false;
    std::optional<models::CapabilitiesDto> lastCapabilities_;

    models::ControllerDescriptor descriptorOf(const SlotBinding& b) const;
    int lowestFreeIndex() const;
    void onAliveTick();

    // The tick's four jobs, in the order it does them. reportedGone answers true when the session
    // is over, which is the only thing that ends a tick early.
    void publishLatency(const SatelliteClient& c);
    void publishAckTelemetry(const SatelliteClient& c);
    bool reportedGone(const SatelliteClient& c);
    void applySteadyState(const SatelliteClient& c);
    void maybeRequestRekey(const SatelliteClient& c);
    void teardownClient();
    // Back to the conservative "no audio" answer, announced when a grant stood.
    void resetHostControllerAudio();
    void retireClient(std::shared_ptr<SatelliteClient> client);
};

} // namespace dish::net
