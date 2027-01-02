// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "ConnectionStore.h"
#include "HTTPClient.h"
#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "PairingOutcome.h"
#include "WifiConnection.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/ReversePairing.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class QTimer;

namespace dish::net {

enum class ConnectionEventKind : std::uint8_t { PairingRequired, Error };

// Reverse (host-initiated) pairing: the dish shows a clientPin, the operator
// types it on the satellite, and the poll loop resolves. The terminal arms are
// sticky until the next request or cancel clears them. IdentityChanged and
// VersionMismatch end an attempt no new code can rescue, so each keeps its own
// arm rather than reading as the operator's decline.
enum class ReversePairingPhase : std::uint8_t {
    Idle,
    AwaitingApproval,
    Approved,
    Declined,
    TimedOut,
    WindowClosed,
    RateLimited,
    IdentityChanged,
    VersionMismatch
};

struct ConnectionEvent {
    ConnectionEventKind kind;
    models::DiscoveredServer server; // only meaningful for PairingRequired
    QString message;                 // only meaningful for Error
};

// Only UserInitiated may toast on failure. The two background intents must fail
// silently, with the row chip's Connecting → Saved/Stale flip as the only cue.
enum class ConnectIntent : std::uint8_t { UserInitiated, AutoReconnect, RetryAfterDeath };

// Owns the pool of live and remembered WiFi sessions and drives the REST control
// plane for each: session PUT on connect, per-controller PUT/DELETE for slot
// changes, the GET-then-rePUT reconcile, terminal-401 handling, close-notify
// teardown, and the reconnect backoff. UDP carries streams only.
class WifiConnectionManager : public QObject {
    Q_OBJECT
  public:
    using ScanFn = std::function<QList<models::DiscoveredServer>(const std::atomic<bool>* cancel)>;

    // `priority` is what each session's receive thread asks for its priority through as it
    // starts (none asks for nothing). `scan` replaces LAN/mDNS discovery in tests; empty uses
    // the real network discoverers. Both are fixed for the manager's life.
    explicit WifiConnectionManager(ConnectionStore* store,
                                   const source::PriorityRequester* priority = nullptr,
                                   QObject* parent = nullptr, ScanFn scan = {});
    ~WifiConnectionManager() override;

    bool isScanning() const { return scanning_; }
    QString deviceName() const { return deviceName_; }
    void setDeviceName(const QString& name);
    QList<models::DiscoveredServer> discoveredServers() const { return discovered_; }
    const QHash<QString, WifiConnection*>& connections() const { return connections_; }
    WifiConnection* get(const QString& id) const { return connections_.value(id, nullptr); }

    // Main thread only.
    bool isPairingInFlight(const QString& id) const { return pairingInFlight_.contains(id); }

    void startDiscovery(bool force = false);
    void stopDiscovery();
    void connectTo(const models::DiscoveredServer& server,
                   ConnectIntent intent = ConnectIntent::UserInitiated);
    void connectToAddress(const QString& host, int httpPort = models::kDefaultHttpPort,
                          int udpPort = models::kDefaultUdpPort);

    struct CustomConnectResult {
        bool ok = false;
        bool pairingStarted = false;
        QString errorMessage;
    };
    using CustomConnectCallback = std::function<void(const CustomConnectResult&)>;
    using HostLookupCallback =
        std::function<void(const QStringList& addresses, const QString& error)>;
    using HostLookupFn = std::function<void(const QString& host, HostLookupCallback done)>;

    // Resolves DNS/mDNS hostnames off the GUI thread, validates private IPv4
    // post-resolution, probes Satellite reachability / pairing, and reports the
    // terminal outcome so CustomConnectionDialog stays open until settled.
    void connectCustomAddress(const QString& host, int httpPort, int udpPort,
                              CustomConnectCallback done, const QString& customName = QString());
    void cancelCustomAddress();

    struct EditAddressResult {
        bool ok = false;
        QString newId;
        QString errorMessage;
    };
    using EditAddressCallback = std::function<void(const EditAddressResult&)>;
    // Updates an existing remembered satellite's IP/hostname, ports, and optional
    // name while migrating its TLS cert pin cleanly and reconnecting.
    void updateConnectionAddress(const QString& oldId, const QString& host, int httpPort,
                                 int udpPort, const QString& name, EditAddressCallback done);
    void cancelUpdateConnectionAddress();
    void setHostLookupForTest(HostLookupFn fn) { hostLookupForTest_ = std::move(fn); }
    void applyDiscoveryForTest(const QList<models::DiscoveredServer>& servers);

    void pairWithPin(const models::DiscoveredServer& server, const QString& pin);

    // Posts a generated clientPin, then polls /api/pair/status until the operator
    // approves. On approval it adopts the key and opens the session exactly like
    // a forward pair. A second request while one is live cancels the first.
    // Driven end to end in test_reverse_pairing_flow against a loopback TLS listener; the decision
    // core it leans on, reducer::nextReversePairingAction, is tested on its own as well.
    void requestReversePairing(const models::DiscoveredServer& server);
    void cancelReversePairing();
    // Explicitly abandons an in-progress pairing attempt (Cancel / dialog close)
    // and drops any non-persisted unpaired connection created for it.
    void abandonPairing(const QString& id);

    // True iff `id` has a persisted pairing key or remembered entry on disk.
    // Unpaired discovered PCs undergoing pairing return false so they stay in
    // "Found on network" until pairing actually succeeds.
    bool hasPersistedPairing(const QString& id) const;

    ReversePairingPhase reversePairingPhase() const { return reversePhase_; }
    QString reversePairingPin() const { return reversePin_; }
    QString reversePairingServerName() const { return reverseServerName_; }
    QString reversePairingServerId() const {
        return reverseServer_.isValid() ? reverseServer_.id() : QString();
    }
    int reversePairingRemainingSec() const;
    int reversePairingRetryAfterSec() const { return reverseRetryAfterSec_; }

    // The plain teardown: a session death, a suspend and a forget all take it, and the silent
    // reconnects still pick the satellite up afterwards.
    void disconnect(const QString& id);
    // The Disconnect the user pressed. The same teardown, and the satellite is then held down:
    // no silent reconnect (the periodic sweep, a discovery scan, a backoff retry) dials it again
    // until the user connects or pairs it, or forgets it. Held for this run only, never saved.
    void disconnectByUser(const QString& id);
    bool isHeldByUser(const QString& id) const { return heldByUser_.contains(id); }
    void forget(const QString& id);
    void autoReconnectAll();
    // Every session closed and its client's threads joined before this returns, with nothing
    // announced: for an owner whose parts the sessions' receive threads call into, and which goes
    // before this manager does.
    void closeSessions();

    // Suspend/resume. Tearing down first matters: a session the machine slept
    // through comes back Faltering, which slips past both autoReconnectAll's
    // not-Live test and connectTo's Live-or-Linking guard, so a bare reconnect
    // would open a second socket beside the frozen one and strand it.
    void prepareForSleep();
    void resumeFromSleep();

    QList<models::RememberedWifi> remembered() const { return store_->remembered(); }

    // Resolves the best DiscoveredServer record for `id` without clobbering saved
    // custom overrides (hostname, name, custom UDP port) with raw discovery fields.
    std::optional<models::DiscoveredServer> resolveKnownServer(const QString& id) const;

    // The support report's GET of one live session's own snapshot, through the same pin gate and
    // proof as every session route, within `timeoutMs`. False, and no request, when the link is not
    // live or holds no key: the caller then has nothing to wait for.
    bool fetchConnectionDiagnostics(const QString& id, int timeoutMs, HTTPClient::RawCb cb);

    // ── Protocol 6 screen, sound and apps control plane ──────────────────────
    // All four return false (and issue no request) when the PC has no live
    // session holding the `screen` grant or no pairing key.
    bool fetchScreen(const QString& id, const QString& acceptLanguage, HTTPClient::ScreenCb cb);
    bool writeScreen(const QString& id, const models::ScreenWriteRequest& request,
                     const QString& acceptLanguage, HTTPClient::ScreenCb cb);
    bool closeScreenApp(const QString& id, const QString& appId, const QString& acceptLanguage,
                        HTTPClient::ScreenCb cb, bool force = false);
    bool fetchScreenTargets(const QString& id, HTTPClient::ScreenTargetsCb cb);
    bool fetchScreenLibrary(const QString& id, const QString& acceptLanguage, const QString& etag,
                            HTTPClient::ScreenLibraryCb cb);
    bool fetchScreenAppArt(const QString& id, const QString& appId, const QString& variant,
                           const QString& etag, HTTPClient::ArtCb cb);
    bool fetchScreenAppArtWithMeta(const QString& id, const QString& appId, const QString& variant,
                                   const QString& etag, HTTPClient::ArtMetaCb cb);
    // ── Protocol v8 Multi-Stream & Cast Overlay control plane ────────────────
    bool fetchScreenDisplays(const QString& id, HTTPClient::ScreenDisplaysCb cb);
    bool fetchScreenStreams(const QString& id, HTTPClient::MultiStreamListCb cb);
    bool createScreenStream(const QString& id, const models::MultiStreamCreateRequest& request,
                            const QString& acceptLanguage, HTTPClient::MultiStreamCb cb);
    bool patchScreenStream(const QString& id, const QString& streamId,
                           const models::MultiStreamPatchRequest& request,
                           const QString& acceptLanguage, HTTPClient::MultiStreamCb cb);
    bool deleteScreenStream(const QString& id, const QString& streamId, bool stopApp,
                            HTTPClient::AckCb cb);
    bool setStreamInputPolicy(const QString& id, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy,
                              HTTPClient::AckCb cb);
    bool setRosterPanicMute(const QString& id, bool muted, HTTPClient::AckCb cb);
    bool setCastOverlay(const QString& id, const models::CastOverlayRequest& request,
                        HTTPClient::AckCb cb);
    void setHandheldFormFactor(bool handheld) noexcept { handheldFormFactor_ = handheld; }
    bool putHostToSleep(const QString& id, HTTPClient::AckCb cb);
    QString macAddressFor(const QString& id) const;
    void rememberMacAddress(const QString& id, const QString& macAddress);
    HTTPClient* httpClient() const noexcept { return http_; }
    void updateClientScreenEpoch(const QString& id, std::uint32_t screenEpoch);

    // Exposes the live session's pairing key + device id for deriving the media
    // lane AEAD key (never written to disk or logs).
    std::optional<std::array<std::uint8_t, 32>> sessionPairingKey(const QString& id) const;
    std::optional<models::RememberedScreenGrant> rememberedScreenGrant(const QString& id) const;

  signals:
    void poolChanged();
    // Kept separate from poolChanged so the hub and AppModel rebuild cascade never
    // runs for a cosmetic 1 Hz figure.
    void poolTelemetryChanged();
    void discoveredChanged();
    void scanningChanged();
    void pairingInFlightChanged();
    void reversePairingChanged();
    // A connection's host grant for controller audio moved: a probe said something new, or its
    // session ended and reset it. The descriptor's audio caps are folded from the grant, so
    // AppModel re-folds the slots bound there. Relayed per connection, as changed() is to
    // poolChanged().
    void hostControllerAudioChanged(const QString& id);
    // Fired when a PC's Protocol 6 `screen` grant changes (PUT, rekey, reconcile, teardown).
    void screenGrantChanged(const QString& id);
    // Fired when 0x0018 SCREEN_STATE announces a newer screen epoch for `id`.
    void screenEpochChanged(const QString& id, std::uint32_t screenEpoch);
    // Not named `event`, which would shadow QObject::event.
    void connectionEvent(const dish::net::ConnectionEvent& evt);
    // Lets the hub roll a binding back when the server rejects a descriptor.
    void slotRegistrationFailed(const QString& slotId);
    // A rejected FORWARD pair, with `reasonToken` one of "wrongPin" |
    // "versionMismatch" | "unreachable" | "pending". Separate from the toast so
    // the pairing sheet can stay open and mark the field inline. Deliberately not
    // raised from pairAndConnect: a background reconnect must never pop an error
    // into a sheet the user did not open.
    void pairingFailed(const QString& connectionId, const QString& reasonToken);
    // Fired when editing a legacy satellite's address changes its derived id so
    // upper layers can migrate active bindings and per-host preferences cleanly.
    void connectionIdMigrated(const QString& oldId, const QString& newId);

  private:
    WifiConnection* ensureConnection(const models::DiscoveredServer& server);
    void wireSlotSync(WifiConnection* conn);
    void pairAndConnect(WifiConnection* conn, const models::DiscoveredServer& server,
                        ConnectIntent intent);
    // The PIN and approval POSTs, at the connection's current offer.
    void sendPinPair(WifiConnection* conn, const models::DiscoveredServer& server,
                     const QString& pin);
    void sendReversePair(WifiConnection* conn, const models::DiscoveredServer& server,
                         const QString& pin);
    // True when a 409's range lowered what THIS request offered and the caller may send again;
    // false when the attempt is over and a user's attempt has been told which end must update.
    bool lowerOfferOrFail(WifiConnection* conn, ConnectIntent intent, int offered, int supported,
                          int supportedMin);
    // The forward pairs' replies: a connect's PIN-less one, and the operator's PIN from the sheet.
    // `sentOn` is the connection the request went out on.
    void onConnectPairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                            const models::DiscoveredServer& server, ConnectIntent intent,
                            int offered, const PairingOutcome::Arm& outcome);
    void onPinPairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                        const models::DiscoveredServer& server, const QString& pin, int offered,
                        const PairingOutcome::Arm& outcome);
    // What a reply for `id` may act on: the connection its request went out on, while that is still
    // the one filed under the id. A Forget in between leaves none, and a Forget and a fresh pair
    // leave a newer one, which an older reply must not reach. Null for either.
    WifiConnection* replyTarget(const QString& id, const QPointer<WifiConnection>& sentOn) const;
    // A pairing reply ends its own request, unless a Forget and a fresh pair have since filed a
    // newer connection under the id, whose own request the flag now stands for.
    void endPairingRequest(const QString& id, const QPointer<WifiConnection>& sentOn);
    // One PUT /api/connections carrying identity, the key proof and the FULL
    // topology, which is what drives the session live.
    void openSession(WifiConnection* conn, const models::DiscoveredServer& server,
                     ConnectIntent intent, bool enforceOldIpPin = true);
    // What a granted PUT carries to key the session with: the token the satellite assigned, and
    // the per-session key derived from it, the salt and the pairing key. The pairing key itself
    // never reaches the UDP path; only this derived key does. Null when the token or the salt is
    // missing or malformed. The connect and the rekey read it the same way.
    struct SessionMaterial {
        std::array<std::uint8_t, 4> token{};
        std::array<std::uint8_t, 32> sessionKey{};
    };
    static std::optional<SessionMaterial>
    sessionMaterialFrom(const models::SessionResponse& resp,
                        const std::array<std::uint8_t, 32>& pairingKey);
    // The connect PUT's reply, in steps: a refusal settles itself; a grant starts the session and
    // then converges the slot changes that raced the round trip. `sentOn` is the connection the
    // PUT went out on.
    void onSessionReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                        const models::DiscoveredServer& server, ConnectIntent intent, int offered,
                        bool askedForScreen, bool enforceOldIpPin,
                        const std::array<std::uint8_t, 32>& pairingKey,
                        const std::vector<reducer::DesiredSlot>& sentDescriptors,
                        const models::SessionResponse& resp, bool pinMismatch);
    // The attempt a PUT answers already ended here, by a user's Disconnect or a sleep. A session
    // the satellite granted meanwhile is handed straight back rather than left holding a slot until
    // its own timeout; any other answer has nobody left to tell.
    void handBackLateGrant(const QString& id, const models::DiscoveredServer& server,
                           const models::SessionResponse& resp);
    // A grant this end cannot carry: the token or salt does not decode, or the controller socket
    // will not open.
    void onGrantUnusable(WifiConnection* conn, const models::DiscoveredServer& server,
                         ConnectIntent intent, const QString& connectionId);
    // Hands a granted session back to the satellite with a REST disconnect.
    void releaseSession(const QString& id, const models::DiscoveredServer& server,
                        const QString& connectionId);
    void onSessionRefused(WifiConnection* conn, const models::DiscoveredServer& server,
                          ConnectIntent intent, int offered, reducer::RestVerdict verdict,
                          const models::SessionResponse& resp);
    void onSessionVersionRefused(WifiConnection* conn, const models::DiscoveredServer& server,
                                 ConnectIntent intent, int offered,
                                 const models::SessionResponse& resp);
    // `connectionId` rides beside `resp` because onSessionReply is where its presence is checked.
    void startSession(WifiConnection* conn, const models::DiscoveredServer& server,
                      const std::shared_ptr<SatelliteClient>& client, const QString& connectionId,
                      const models::SessionResponse& resp, const SessionMaterial& material,
                      bool askedForScreen, bool enforceOldIpPin = true);
    bool asksForScreen(const WifiConnection& conn, int protocolVersion) const;
    void recordScreenGrant(const QString& id, const models::ScreenGrant& grant);
    void convergeLateSlots(WifiConnection* conn, const std::vector<reducer::DesiredSlot>& sent);
    // GET-then-maybe-rePUT, fired when the enriched ack drifts.
    void reconcile(WifiConnection* conn, const models::DiscoveredServer& server);
    void onReconcileReply(const QString& id, const std::shared_ptr<SatelliteClient>& client,
                          std::uint64_t generation, const models::SessionViewDto& view);
    // Re-PUT for a fresh token/salt/key on the SAME socket, so there is no state
    // blip visible to the UI.
    void rekey(WifiConnection* conn, const models::DiscoveredServer& server);

    // The rekey PUT's reply, in three steps: is this still the session that asked, does the reply
    // carry material, and adopt it. The same steps dish-windows names the same way.
    struct RekeyRequest;
    void onRekeyReply(const RekeyRequest& request, const std::array<std::uint8_t, 32>& pairingKey,
                      const models::SessionResponse& resp, bool pinMismatch);
    void adoptRekey(WifiConnection* c, const RekeyRequest& request,
                    const models::SessionResponse& resp, const SessionMaterial& material);
    // Controller audio and driver availability can change between sessions or on a failed plug.
    void probeHostCapabilities(const QString& id, const models::DiscoveredServer& server);
    void onHostCapabilities(const QString& id, const std::shared_ptr<SatelliteClient>& client,
                            std::uint64_t generation, const models::CapabilitiesDto& caps);
    struct SlotRequest {
        QString id;
        QString connectionId;
        QString slotId;
        int index;
        std::uint64_t generation;
        std::shared_ptr<SatelliteClient> client;
    };
    void clearSessionRequests(const QString& id);
    SlotRequest beginSlotRequest(const WifiConnection& conn, const QString& connectionId,
                                 const QString& slotId, int index);
    WifiConnection* currentSlotTarget(const SlotRequest& request) const;
    void syncSlot(const QString& id, const QString& slotId);
    void onSlotSynced(const SlotRequest& request, const models::ControllerPutResponse& resp);
    void deleteSlot(const QString& id, int ctrlIdx);
    void onSlotDeleted(const SlotRequest& request, const models::ControllerPutResponse& resp);
    void handleServerClose(WifiConnection* conn, const models::DiscoveredServer& server,
                           std::uint8_t reason);
    // Never runs for UserInitiated; a user tap resets the curve.
    // `failure` is diagnostic only: it selects what gets logged, never whether
    // or how long we retry. The curve stays a pure function of the attempt.
    void scheduleRetry(const models::DiscoveredServer& server, ConnectIntent intent,
                       reducer::TransportFailure failure = reducer::TransportFailure::None);
    // A backoff timer's end: retries unless a disconnect came after it was armed.
    void onRetryDue(const QString& id, const models::DiscoveredServer& server,
                    std::uint64_t generation);

    // Only when a CustomConnectionDialog attempt is waiting on `id`, consumes and
    // notifies it so the dialog closes on success/pairing or stays open with an
    // inline error on failure without firing a duplicate toast.
    void applyDiscoveryResults(const QList<models::DiscoveredServer>& next);
    void lookupHost(const QString& host, HostLookupCallback done);
    void connectResolved(const models::DiscoveredServer& server, ConnectIntent intent);
    void beginSessionOrPair(WifiConnection* conn, const models::DiscoveredServer& server,
                            ConnectIntent intent);
    bool isRemembered(const QString& id) const;
    std::optional<models::RememberedWifi> rememberedRowFor(const QString& id) const;
    bool anyOtherConnectionUsesIp(const QString& ip, const QString& excludeId) const;
    bool anyOtherSatelliteUsesIp(const QString& ip, const QString& excludeId) const;
    void retireConnection(const QString& id);
    void dropTransientConnectionIfUnpaired(const QString& id);
    void dropIdleTransientCustomConnections();
    void clearReversePairingState();
    void startCustomSatelliteProbe(std::uint64_t generation, const QString& resolvedIp,
                                   const QString& hostname, const QString& customName, int httpPort,
                                   int udpPort, CustomConnectCallback done);
    void applyUpdatedConnectionAddress(std::uint64_t generation, const QString& oldId,
                                       const QString& resolvedIp, const QString& hostname,
                                       int httpPort, int udpPort, const QString& customName,
                                       const EditAddressCallback& done);
    bool finishCustomSuccess(const QString& id, bool pairingStarted);
    bool finishCustomFailure(const QString& id, const QString& errorMessage);
    struct CustomTarget {
        models::DiscoveredServer server;
        QString upgradedFromLegacyIpId;
    };
    CustomTarget customTargetFor(const QString& resolvedIp, const QString& hostname,
                                 const QString& customName, int httpPort, int udpPort) const;

    void emitErrorIfUserInitiated(ConnectIntent intent, const QString& message);
    // The addresses no request may go to: an IPv6 one, which the IPv4-only satellite can never
    // answer, and a public one. True when refused, with the error already raised.
    bool refusesAddress(const models::DiscoveredServer& server, ConnectIntent intent);
    // Whether a key is on file for a satellite at `host` (excluding `excludeId` if
    // provided): what a pin there stands in front of. Checks both live connections
    // and persisted remembered rows.
    bool pinGuardsAPairingAt(const QString& host, const QString& excludeId = QString()) const;
    // Every user action on a satellite starts its reconnect story over: the backoff, the logged
    // cause and a hold from an earlier Disconnect.
    void clearForUserAction(const QString& id);
    void markStale(const QString& id);

    // One pairStatus round-trip, fed with the elapsed clock through
    // reducer::nextReversePairingAction to decide re-arm / open / abort.
    void pollReverseStatus();

    // Reverse pairing in order: arm an attempt, send it, read the reply, and poll for the
    // operator's answer. The same names dish-windows uses for the same steps.
    static QString drawReversePin(const QString& avoid = QString());
    void armReverseAttempt(const models::DiscoveredServer& server,
                           const QString& avoidPin = QString());
    bool reverseAttemptIsCurrent(const models::DiscoveredServer& server, const QString& pin) const;
    void startReversePoll();
    void adoptReverseGrant(const models::DiscoveredServer& server, const QString& sharedKeyHex);
    void applyReverseOutcome(const models::DiscoveredServer& server, int offered,
                             const models::PairResponse& response, bool pinMismatch);
    // `sentOn` is the connection the POST went out on.
    void onReversePairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                            const models::DiscoveredServer& server, const QString& pin, int offered,
                            const models::PairResponse& response, bool pinMismatch);
    static reducer::ApprovalReply approvalReplyOf(const models::PairResponse& status);
    void applyReverseAction(reducer::ReversePairingAction action, const QString& sharedKeyHex,
                            int retryAfterSec, const models::DiscoveredServer& server);
    void onReverseStatusReply(const models::PairResponse& status, bool pinMismatch,
                              const models::DiscoveredServer& server);
    void setReversePhase(ReversePairingPhase phase);
    void finishReverse(ReversePairingPhase terminal);

    // nullopt when the stored key is absent or undecodable, both of which mean
    // re-pair.
    struct Credentials {
        std::array<std::uint8_t, 32> pairingKey{};
        QString proof;
    };
    std::optional<Credentials> credentialsFor(const QString& id) const;
    // Drops the key, parks Stale and stops retrying. Centralised so every REST
    // path treats a terminal auth failure identically.
    void onTerminalAuthFailure(WifiConnection* conn, const QString& id, ConnectIntent intent);
    Q_INVOKABLE void drainPendingDiscovery();
    void reapFinishedDiscoveryWorkers();

    ConnectionStore* store_;
    HTTPClient* http_;
    QString deviceId_;
    QString deviceName_;

    // A reply looks its connection up here by id and acts on it only if it is still the object the
    // request went out on: forget() hands a connection to deleteLater, so a pointer held across a
    // round trip can dangle, and a Forget followed by a fresh pair files a new object under the
    // same id, which a reply from before the Forget must not reach.
    QHash<QString, WifiConnection*> connections_;
    // Closes the clients the sessions let go of, off the GUI thread; each session holds it too.
    std::shared_ptr<ClientReaper> reaper_ = std::make_shared<ClientReaper>();
    const source::PriorityRequester* const priority_;
    const ScanFn scan_;
    QList<models::DiscoveredServer> discovered_;
    std::unordered_map<std::string, int> discoveredMisses_;
    bool scanning_ = false;
    bool handheldFormFactor_ = false;
    std::uint64_t discoveryGeneration_ = 0;
    std::shared_ptr<std::atomic<bool>> discoveryCancel_;
    struct DiscoveryMailbox {
        std::mutex mtx;
        WifiConnectionManager* owner = nullptr;
        std::uint64_t pendingGen = 0;
        std::optional<QList<models::DiscoveredServer>> pendingResults;
    };
    struct DiscoveryWorker {
        std::shared_ptr<std::atomic<bool>> done;
        std::thread thread;
    };
    std::shared_ptr<DiscoveryMailbox> discoveryMailbox_ = std::make_shared<DiscoveryMailbox>();
    std::vector<DiscoveryWorker> discoveryWorkers_;

    struct CustomAttempt {
        std::uint64_t generation = 0;
        QString connectionId;
        bool transientConnection = false;
        CustomConnectCallback done;
    };
    std::uint64_t customAttemptGen_ = 0;
    std::optional<CustomAttempt> customAttempt_;
    std::uint64_t editAddressGen_ = 0;
    // Manual custom connections created without prior remembered/paired state; kept
    // reachable across handoff to PairingDialog and dropped if pairing is cancelled.
    QSet<QString> transientCustomConnections_;
    // Monotonic generation per connection id for async hostname re-resolution on
    // reconnect. Cleared on disconnect/forget/sleep so stale lookups are ignored.
    std::uint64_t nextReconnectLookupGen_ = 0;
    QHash<QString, std::uint64_t> reconnectLookupGen_;
    HostLookupFn hostLookupForTest_;
    QSet<QString> pairingInFlight_;
    // Drives the backoff. Reset on a successful session or any user action.
    QHash<QString, int> retryAttempts_;
    // Last logged cause per satellite, so a box that stays off does not write
    // one identical line per backoff tick. Cleared whenever the id settles.
    QHash<QString, reducer::TransportFailure> lastFailure_;
    // Bumped by every disconnect. A retry carries the value it was armed under, so one armed before
    // a disconnect does not dial again after it. Never erased: a retry armed before a forget must
    // not match a connection re-created later under the same id.
    QHash<QString, std::uint64_t> retryGeneration_;
    // Satellites the user disconnected, which no silent reconnect may dial. Per run on purpose:
    // at launch every remembered satellite reconnects, and Forget is the lasting way out.
    QSet<QString> heldByUser_;
    // Single-flight guard: the ack ticks every second but the GET can take longer.
    QHash<QString, std::uint64_t> reconcileInFlight_;
    // An index and even a connection id can be reused while the previous reply is in flight.
    std::uint64_t nextRequestGeneration_ = 0;
    QHash<QString, std::uint64_t> pendingCapabilities_;
    // Retain completed revisions too. A retry may finish while an older renewal is outstanding.
    QHash<QString, QHash<int, std::uint64_t>> latestSlotRequests_;

    ReversePairingPhase reversePhase_ = ReversePairingPhase::Idle;
    QString reversePin_;
    QString reverseServerName_;
    models::DiscoveredServer reverseServer_;
    QTimer* reverseTimer_ = nullptr;
    std::int64_t reverseElapsedMs_ = 0;
    std::int64_t reverseDeadlineMs_ = 0;
    int reverseRetryAfterSec_ = 0;
    // Disambiguates a "none" reply: after a pending, it means the operator's deny
    // erased the row and is terminal; before one, it is just the POST-to-first-poll
    // race and is tolerated. Reset per attempt.
    bool reverseSawPending_ = false;
    bool reversePollInFlight_ = false;
};

} // namespace dish::net
