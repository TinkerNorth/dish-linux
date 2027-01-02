// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the whole Moonlight-host subsystem beside the satellite WifiConnection
// pool: the client identity, the remembered-host store, mDNS discovery, the
// PIN pairing flow and the live sessions. Presents the same shape the rest of
// the app already consumes for satellites (a list of rows with a link state,
// pair/forget commands, a per-slot hot-path sender), so the UI and the
// controller-routing plumbing treat a Moonlight host as one more connection.
//
// ONE SESSION PER HOST, REFERENCE COUNTED. A Moonlight session carries up to
// four controllers (a controller number plus an active mask), so it belongs to
// the HOST and not to a binding. The first binding on a host starts or joins
// it and settles the app; every later binding only announces its own pad. The
// last unbind hands the app back with /cancel, so nothing is left stranded.
//
// TRUST IS REMEMBERED AND VERIFIED LAZILY. There is no bidirectional liveness
// to watch: probe() re-asks the host on entering a screen and before starting a
// session, and nothing polls.

#pragma once

#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "core/moonlight/MoonlightServerInfo.h"
#include "core/reducer/RestOutcome.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/MoonlightIdentityRepository.h"
#include "source/moonlight/MoonlightDiscovery.h"
#include "source/moonlight/MoonlightHttp.h"
#include "source/moonlight/MoonlightPairingFlow.h"
#include "source/moonlight/MoonlightSession.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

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

class QThread;

namespace dish::source {
class PriorityRequester;
}

namespace dish::source::moon {

// One app the host offers, as /applist returns it.
struct MoonlightApp {
    QString id;
    QString title;
    bool hdrSupported = false;
};

// A row the UI renders, aligned with the satellite ConnectionSummary vocabulary.
struct MoonlightRow {
    QString uuid;
    QString name;
    QString address;
    bool paired = false;
    bool discovered = false;
    // True once /serverinfo answered cleanly (plain + verified TLS for paired
    // hosts), allowing manual-IP / non-mDNS hosts to settle online cleanly.
    bool probeAnswered = false;
    MoonlightLinkState link = MoonlightLinkState::Idle;

    [[nodiscard]] bool reachable() const noexcept {
        return discovered || probeAnswered || link == MoonlightLinkState::Live;
    }
    // Remembered trust, verified this visit where the host answered. Never a
    // liveness light: a Moonlight host cannot report one.
    moonlight::HostTrust trust = moonlight::HostTrust::NotPaired;
    // The richer phase the row chip reads, converged with dish-windows.
    moonlight::HostPhase phase = moonlight::HostPhase::Idle;
    // Controllers currently riding this host's session.
    int controllers = 0;
    QString lastAppId;
    QString lastAppName;
    int controllerType = repository::kMoonlightControllerTypeAuto;
    int httpPort = 47989;
    QString macAddress;
    QString vendor; // "apollo"|"vibepollo"|"sunshine"|"wolf"|"punktfunk"|"moonlight"
    bool apolloViewOnly = false;
    bool playStreaming = false;
};

class MoonlightManager : public QObject {
    Q_OBJECT
  public:
    using ScanFn = std::function<QList<DiscoveredMoonlightHost>(const std::atomic<bool>* cancel)>;

    // `settings` co-tenants the shared connection-store file; nullptr → default.
    // Taken by const reference, not by value as the repositories take it: this
    // shares the pointer with three collaborators rather than sinking it.
    // `scan` replaces mDNS discovery in tests; empty runs MoonlightDiscovery::discover.
    explicit MoonlightManager(const std::shared_ptr<QSettings>& settings = nullptr,
                              QObject* parent = nullptr,
                              const PriorityRequester* priority = nullptr, ScanFn scan = {},
                              bool mixedStanding = false);
    ~MoonlightManager() override;

    QList<MoonlightRow> rows() const;
    bool isScanning() const { return scanning_; }
    // A uuid this subsystem knows: a remembered host, or one discovery found.
    bool knows(const QString& uuid) const;
    bool isRemembered(const QString& uuid) const { return hostRepo_.get(uuid).has_value(); }
    std::optional<MoonlightRow> row(const QString& uuid) const;
    // The host's version as its last answered /serverinfo gave it ("7.1.431.-1"), for the support
    // report; empty before one answered. Its state and PairStatus are not kept from that answer:
    // over plaintext they describe an unpaired asker, not this client.
    QString serverAppVersion(const QString& uuid) const;

    // Kicks a background mDNS scan; merges results into the discovered set.
    void startDiscovery(bool force = false);
    void stopDiscovery();

    // Adds (or refreshes) a host by address the user typed; it appears as an
    // unpaired discovered row so the user can start pairing.
    void addManualHost(const QString& address, const QString& name = QString(),
                       int httpPort = 47989, int httpsPort = 47984);

    // Probes /serverinfo first and persists/lists the host ONLY once it answers
    // as a reachable Moonlight host, so failed custom entries stay inline on
    // CustomConnectionDialog without creating ghost rows.
    using CustomProbeCallback =
        std::function<void(bool ok, reducer::TransportFailure failure, int httpStatus)>;
    void probeAndAddManualHost(const QString& address, const QString& name, int httpPort,
                               int httpsPort, CustomProbeCallback done);
    void cancelCustomProbe();

    // Begins PIN pairing. pairingPinChanged() then carries the PIN to show.
    void pair(const QString& uuid);
    void cancelPairing();
    QString pairingPin() const { return pairingFlow_->pin(); }
    QString pairingHostUuid() const { return pairingFlow_->hostUuid(); }
    bool pairingActive() const { return pairingFlow_->active(); }
    // The last attempt finished not-ok and the user has not started another.
    bool pairingRefused(const QString& uuid) const;
    // Why it finished not-ok, as the pairingFinished token. Empty when the last
    // attempt on this host did not fail. The surfaces need it because a refused
    // PIN and an unreachable host are the same STATE and different advice.
    QString pairingRefusedReason(const QString& uuid) const;

    // Re-asks the host what it is: reachable, still paired, still the same
    // machine. Client-initiated by definition; call it on entering a screen and
    // before starting a session, never on a timer.
    void probe(const QString& uuid);

    // GET /applist over the pinned mutual-TLS channel. The list is HTTPS and
    // paired-only, so an unpaired host answers 404 and this reports a failure
    // the UI renders rather than an empty list it would present as truth.
    void refreshApps(const QString& uuid);
    QList<MoonlightApp> apps(const QString& uuid) const;

    // GET /appasset?appid=<id> over pinned mutual-TLS for Play Card & All Apps box art.
    using AppAssetCb = std::function<void(int httpStatus, const QByteArray& imageBytes)>;
    void fetchAppAsset(const QString& uuid, const QString& appId, AppAssetCb cb);

    // Starts/stops a full video+audio Play session backed by Dish's hardware
    // video decoder and PipeWire/SDL2 audio output (D-98).
    bool startPlayApp(const QString& uuid, const QString& appId, const QString& appName,
                      const moonrtsp::StreamConfig& streamConfig,
                      screen::VideoFrameExchange* frameExchange,
                      const screen::VideoCapabilities& videoCaps,
                      PriorityRequester* mediaPriority = nullptr);
    bool reconfigurePlayApp(const QString& uuid, const moonrtsp::StreamConfig& streamConfig);
    void stopPlayApp();
    void setPlayAudioMuted(bool muted) noexcept;
    bool activePlayAudioMuted() const noexcept;
    QString activePlayHostUuid() const { return activePlayUuid_; }
    bool activePlayHdr10() const noexcept;
    moonwire::HdrMetadata activePlayHdrMetadata() const noexcept;
    bool activePlayReconfiguring() const noexcept;
    const dish::screen::ViewerCounters* activePlayCounters() const noexcept;
    MoonlightHttp* httpClient() const noexcept { return http_; }

    // Drops EVERYTHING this subsystem holds about one host: the remembered row
    // (the pairing anchor lives in it, so the pin goes with it), the discovered
    // entry, the probe verdict, the app list, the bindings and the session that
    // carried them. Callers above own the routes and the per-slot picks and
    // must retire those first; AppModel::forgetMoonlightHost is that caller.
    void forget(const QString& uuid);

    // Tells a paired host to end whatever app it is running, tearing down our
    // own session first when one is under way or up. The protocol's own way out
    // of "an app is already running", and the only one when the host will not
    // hand that session over. /cancel answers 200 either way, so this re-probes
    // after.
    void quitHostApp(const QString& uuid);
    void disconnectHost(const QString& uuid);

    void setLastApp(const QString& uuid, const QString& appId, const QString& appName);
    void setControllerType(const QString& uuid, int type);
    // Pure validation of an address/port update; empty string means valid.
    QString validateHostAddressUpdate(const QString& uuid, const QString& address,
                                      int httpPort) const;
    // Updates a remembered Moonlight host's address, HTTP port, and optional
    // display name while keeping its pinned server certificate intact. Returns
    // an empty string on success or a localized error message.
    QString updateHostAddress(const QString& uuid, const QString& address, int httpPort,
                              const QString& name = QString());

    // ── Bindings (the reference count) ──────────────────────────────────────
    // Records the binding and, once the host is paired, starts or joins its
    // session and announces this pad. Returns the controller number, or nullopt
    // when the host is not paired yet (the binding is still recorded: a binding
    // is a durable intent and the session is attempted when the pad is used).
    std::optional<std::uint8_t> bindController(const QString& slotId, const QString& uuid,
                                               int storedType,
                                               const moonlight::SourceCapabilities& source);
    void unbindController(const QString& slotId);
    QString boundHostFor(const QString& slotId) const;
    QStringList boundSlots(const QString& uuid) const;
    int controllerCount(const QString& uuid) const;
    std::optional<std::uint8_t> controllerNumber(const QString& slotId) const;

    // ── Standing bindings (what a restart keeps) ─────────────────────────────
    // A binding the user applied, kept across restarts and put back by the app model
    // when its pad is present. Separate from bindings_, which is live routing.
    std::vector<repository::MoonlightBinding> standingBindings() const;
    std::optional<repository::MoonlightBinding> standingBinding(const QString& slotId) const;
    void rememberBinding(const repository::MoonlightBinding& binding);
    void forgetBinding(const QString& slotId);

    // Everything the binding-flow render contract reads about one host, from
    // the point of view of `slotId` (empty for a binding that does not exist
    // yet). Pure data; MoonlightSessionUi turns it into exactly one state.
    moonlight::SessionUiInputs uiInputs(const QString& uuid, const QString& slotId) const;

    // The live session for a host, or nullptr. The routing layer holds the
    // returned pointer only for the duration of one call.
    MoonlightSession* session(const QString& uuid) const;

    // Host->local actuation, called on the session's control stream thread
    // with the host and the controller number the event named (one session
    // drives up to four pads), for a router that resolves the pad without the
    // Qt thread. Installed once, before the first session.
    using RumbleSink =
        std::function<void(const std::string& hostUuid, std::uint8_t controllerNumber,
                           std::uint16_t strong, std::uint16_t weak)>;
    using LedSink = std::function<void(const std::string& hostUuid, std::uint8_t controllerNumber,
                                       std::uint8_t r, std::uint8_t g, std::uint8_t b)>;
    using TriggerEffectsSink = std::function<void(
        const std::string& hostUuid, std::uint8_t controllerNumber,
        const std::array<std::uint8_t, 11>& left, const std::array<std::uint8_t, 11>& right)>;
    using PlayerLedsSink = std::function<void(const std::string& hostUuid,
                                              std::uint8_t controllerNumber, std::uint8_t ledMask)>;
    // Every session's stop, now: its control thread is joined before this returns.
    void stopSessions();
    void setRumbleSink(RumbleSink sink) { rumbleSink_ = std::move(sink); }
    void setLedSink(LedSink sink) { ledSink_ = std::move(sink); }
    void setTriggerEffectsSink(TriggerEffectsSink sink) { triggerEffectsSink_ = std::move(sink); }
    void setPlayerLedsSink(PlayerLedsSink sink) { playerLedsSink_ = std::move(sink); }

    // The pad's Motion switch: whether the user lets a slot's motion reach its host. Asked on the
    // main thread when the slot binds and again by refreshMotionSwitches, and handed to the
    // session the slot rides, where the sensor thread reads it. The arrival still declares the
    // pad's sensors, as dish-android's does: the switch stops the samples, and turning it back on
    // costs the pad no replug. With no switch set, motion goes out.
    using MotionSwitch = std::function<bool(const QString& slotId)>;
    void setMotionSwitch(MotionSwitch motionSwitch);
    // Asks the switch again for every bound slot, after the user turned one.
    void refreshMotionSwitches();

    // A host's touchpad pick as the store holds it, empty for a host never picked for. Read when a
    // slot binds, which Apply does after writing the pick, and handed to the session the slot
    // rides: a pad's touches reach the host only where the pick lets them, and the contact the host
    // holds is lifted when they stop. With no pick to read, every host reads as never picked for.
    using TouchpadPick = std::function<std::optional<std::string>(const QString& hostUuid)>;
    void setTouchpadPick(TouchpadPick touchpadPick);

  signals:
    void rowsChanged();
    void scanningChanged();
    void pairingChanged();
    // reasonToken: "" on success, else "unreachable"|"wrongPin"|"declined"|"crypto".
    void pairingFinished(const QString& uuid, bool ok, const QString& reasonToken);
    // reasonToken: one of MoonlightSession's, e.g. "unreachable"|"trustLost"
    // |"appAlreadyRunning"|"resumeFailed"|"dropped"|"hostEnded".
    void sessionFailed(const QString& uuid, const QString& reasonToken);
    void hostAppCancelled(const QString& uuid, bool ok);
    void appsChanged(const QString& uuid);
    void probeFinished(const QString& uuid);
    void playHdrModeChanged(const QString& uuid, bool enabled);
    void playReconfigureFinished(const QString& uuid, bool ok);

  private:
    // What the last probe of one host learned. Absent means never asked.
    struct HostProbe {
        bool inFlight = false;
        bool answered = false;
        bool paired = false;
        bool identityChanged = false;
        bool trustRejected = false;
        // The host's own version from the last plaintext /serverinfo that answered, for the
        // support report.
        QString appVersion;
        QString macAddress;
        QString vendor;
        bool apolloViewOnly = false;
    };

    // The /applist read for one host.
    struct AppCache {
        bool inFlight = false;
        bool read = false;
        bool failed = false;
        QList<MoonlightApp> apps;
    };

    void ensureIdentityLoaded();
    Q_INVOKABLE void drainPendingDiscovery();
    void reapFinishedDiscoveryWorkers();
    void onDiscovered(const QList<DiscoveredMoonlightHost>& hosts);
    // Records the refusal, says so in the log, and tells the surfaces. Every
    // way pair() can end without reaching the wire goes through here: a Pair
    // that returns quietly is a Pair the user watches do nothing.
    void refusePairing(const QString& uuid, const QString& reasonToken);
    // Promotes a host the user has ACTED on from the scan set to the remembered
    // store, still unpaired. Interest is durable: a host that exists only in a
    // discovery result cannot carry a binding, keep an app pick or survive the
    // next sweep, so choosing it as a destination has to write it down.
    void rememberDestination(const QString& uuid);
    // Bumped by forget(). A reply captures the epoch its request was made
    // under and drops itself when it no longer matches, because probes_ and
    // appCache_ are written through QHash::operator[], which INSERTS: a late
    // callback would otherwise re-create the record forget() just dropped and
    // leave a forgotten host rendering the trust it had before.
    quint64 epochOf(const QString& uuid) const { return epochs_.value(uuid, 0); }

    // probe in order: where to ask, what the plaintext port said, what the TLS port said, and the
    // two signals every settled probe ends with.
    struct ProbeTarget {
        QString address;
        int httpPort = 47989;
        int httpsPort = 47984;
        QString rememberedUuid;
        bool remembered = false;
        QString serverCertPem;
    };
    std::optional<ProbeTarget> probeTargetFor(const QString& uuid) const;
    void onPlainServerInfo(const QString& uuid, const ProbeTarget& target, quint64 epoch,
                           int status, const QByteArray& body);
    void onTlsServerInfo(const QString& uuid, const QString& address, quint64 epoch, int status,
                         const QByteArray& body);
    void finishProbe(const QString& uuid);
    // rows()' two kinds of row, and the one question both ask of the pairing flow.
    bool pairingWith(const QString& uuid) const;
    MoonlightRow rememberedRow(const repository::MoonlightHost& host) const;
    MoonlightRow discoveredRow(MoonlightRow row) const;
    // forget's two named steps; the ordering between them lives in forget itself.
    void cancelPairingWith(const QString& uuid);
    void dropRecordsFor(const QString& uuid);

    // refreshApps' reply: dropped if a forget outran it, then refused or read.
    void onAppListReply(const QString& uuid, quint64 epoch, const QString& address, int status,
                        const QByteArray& body);
    void onAppListRefused(const QString& uuid, const QString& address, int status,
                          const std::optional<moonxml::Status>& refusal);
    void onAppListRead(const QString& uuid, const QString& address,
                       const std::vector<moonxml::AppEntry>& entries);
    // The remembered pick is missing from a list the host answered with; such a pick is never
    // launched.
    bool pickRemoved(const repository::MoonlightHost& host) const;
    // What the Motion switch answers for a slot: yes with no switch set.
    bool motionSwitchAllows(const QString& slotId) const;
    // Hands the switch's answer to the session the slot rides, where sendMotion reads it.
    void readMotionSwitch(const QString& slotId);
    std::optional<std::string> touchpadPickFor(const QString& uuid) const;
    // Hands the session whether the pad under `number` lets its touches reach the host.
    void readTouchpadPick(MoonlightSession& session, std::uint8_t number, const QString& uuid,
                          int storedType, const moonlight::SourceCapabilities& source);
    MoonlightSession* ensureSession(const repository::MoonlightHost& host);
    void wireSession(MoonlightSession* session, const QString& uuid);
    // Starts the session if nothing is running on it yet. The app comes from
    // the remembered pick, or the first row /applist returned, or the host's
    // own default.
    void ensureSessionRunning(MoonlightSession* session, const repository::MoonlightHost& host);

    std::shared_ptr<QSettings> settings_;
    repository::MoonlightIdentityRepository identityRepo_;
    repository::MoonlightHostRepository hostRepo_;
    MoonlightHttp* http_;
    std::unique_ptr<MoonlightPairingFlow> pairingFlow_;

    QString deviceName_;
    bool identityReady_ = false;
    bool mixedStanding_ = false;

    bool scanning_ = false;
    std::uint64_t discoveryGeneration_ = 0;
    std::shared_ptr<std::atomic<bool>> discoveryCancel_;
    struct DiscoveryMailbox {
        std::mutex mtx;
        MoonlightManager* owner = nullptr;
        std::uint64_t pendingGen = 0;
        std::optional<QList<DiscoveredMoonlightHost>> pendingResults;
    };
    struct DiscoveryWorker {
        std::shared_ptr<std::atomic<bool>> done;
        std::thread thread;
    };
    std::shared_ptr<DiscoveryMailbox> discoveryMailbox_ = std::make_shared<DiscoveryMailbox>();
    std::vector<DiscoveryWorker> discoveryWorkers_;
    // Discovered-but-not-yet-remembered hosts, keyed by a synthetic uuid
    // ("addr:<address>") until serverinfo hands back the real one.
    QHash<QString, MoonlightRow> discovered_;
    std::unordered_map<std::string, int> discoveredMisses_;
    std::uint64_t customProbeGen_ = 0;
    QHash<QString, MoonlightSession*> sessions_;
    QHash<QString, HostProbe> probes_;
    QHash<QString, AppCache> appCache_;
    // Re-entrancy guards: a synchronous signal (such as probeFinished on an unknown host or
    // appsChanged on an unpaired host) must never let a connected slot recurse back into the
    // same call and blow the stack.
    QSet<QString> probingGuard_;
    QSet<QString> refreshingAppsGuard_;
    // The host whose last pairing attempt was refused, cleared when another
    // one starts or the row is forgotten, and the token that says why.
    QString pairingRefusedUuid_;
    QString pairingRefusedReason_;
    // uuid -> forget generation. Absent is generation 0, so a host nobody has
    // forgotten costs nothing; the entry SURVIVES forget() because it is the
    // tombstone the in-flight replies are compared against.
    QHash<QString, quint64> epochs_;
    // slotId -> host uuid. The binding table; the session's own PadSlots owns
    // the controller numbers.
    QHash<QString, QString> bindings_;

    RumbleSink rumbleSink_;
    LedSink ledSink_;
    TriggerEffectsSink triggerEffectsSink_;
    PlayerLedsSink playerLedsSink_;
    QString activePlayUuid_;
    MotionSwitch motionSwitch_;
    TouchpadPick touchpadPick_;
    const PriorityRequester* const priority_ = nullptr;
    const ScanFn scan_;
};

} // namespace dish::source::moon
