// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Coordinates Protocol 6 screen, sound, and app sessions across paired
// Satellite PCs:
//   - Polls GET /api/screen on screenEpoch advances and connection-up
//   - Dispatches M1 sparse POST /api/screen writes and DELETE /api/screen/apps/{id}
//   - Manages the single active media pipeline (ScreenMediaSocket,
//     ScreenMediaReceiver, ScreenVideoDecoder, ScreenAudioOutput)
//   - Publishes decoded frames through wait-free VideoFrameExchange + eventfd
//   - Drives the 10-minute still-picture display-wake hold (never for sound alone)
//   - Manages sound-alone MPRIS2 (ScreenMpris) and audio-unplug -> audio:"none"
//   - Executes D-91 "Bindings made by playing" with Undo toast action

#pragma once

#include "Models/ScreenModels.h"
#include "architecture/Observable.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamClock.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/AppArtCache.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaReceiver.h"
#include "source/screen/ScreenMpris.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source {
class DishNotifications;
class PriorityRequester;
class StreamQuickSettingsStore;
namespace moon {
class MoonlightManager;
}
} // namespace dish::source

namespace dish::source::screen {

class ScreenSessionManager : public QObject {
    Q_OBJECT

  public:
    struct BoundPadRecord {
        QString slotId;
        QString name;
    };

    struct HostHooks {
        // Binds all connected, unbound physical controllers to `connectionId`
        // (D-91 "Bindings made by playing"). Returns the pads actually bound.
        std::function<std::vector<BoundPadRecord>(const QString& connectionId)> bindUnboundPads;
        // Undoes the exact bindings created above.
        std::function<void(const std::vector<QString>& slotIds)> unbindPads;
        // Brings the Dish window forward (from MPRIS Raise).
        std::function<void()> raiseWindow;
    };

    ScreenSessionManager(net::WifiConnectionManager* wifi, DishNotifications* notifications,
                         PriorityRequester* priority, HostHooks hooks = {},
                         QObject* parent = nullptr, moon::MoonlightManager* moonlight = nullptr,
                         StreamQuickSettingsStore* quickSettings = nullptr);
    ~ScreenSessionManager() override;

    ScreenSessionManager(const ScreenSessionManager&) = delete;
    ScreenSessionManager& operator=(const ScreenSessionManager&) = delete;

    // Wait-free frame exchange consumed by ScreenVideoItem on the QRhi thread.
    VideoFrameExchange* frameExchange() noexcept { return &frameExchange_; }

    // Thread-safe artwork cache shared with QQuickAsyncImageProvider.
    std::shared_ptr<AppArtCache> artCache() const noexcept { return artCache_; }

    // Tracks the Play window's active QScreen* so display probing follows monitor
    // moves and SteamOS dock/undock transitions instead of hardcoding primaryScreen().
    void setActivePlayScreen(QScreen* screen);
    dish::screen::DisplayProbeSnapshot currentDisplayProbe() const;
    QString resolvedAutoDisplaySummary() const;
    QVariantMap hostStreamCapabilitiesFor(const QString& pcId) const;
    static models::ScreenWriteRequest
    buildLiveQuickSettingsWrite(const dish::screen::ResolvedStreamSettings& resolved,
                                bool clientChroma444Supported);

    // Direct C++ wakeup invoked on the GUI thread when a decoded video frame
    // arrives, bypassing per-frame QML JS signal dispatch.
    void setFrameWakeCallback(std::function<void()> cb) { frameWakeCallback_ = std::move(cb); }

    // Lock-free canonical 14-field D-95 per-stage telemetry mailbox (zero
    // mutexes; consumed by Diagnostics and Thread B's Play Telemetry HUD).
    const dish::screen::ScreenTelemetryMailbox& telemetryMailbox() const noexcept {
        return telemetryMailbox_;
    }
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const {
        return telemetryMailbox_.read();
    }
    // Driven by decoded picture arrival & 10-minute still-picture lapse (D-91).
    // Never true for sound alone.
    const arch::Observable<bool>& screenPictureAwake() const noexcept {
        return screenPictureAwake_;
    }

    // D-94: Non-empty exclusively while Dish holds a PC's sound alone ("Sound
    // here", no picture showing locally). Drives the Linux SNI tray status row
    // ("Sound on <PC>") and stop action ("Stop playing the sound").
    const arch::Observable<std::string>& soundAlonePcName() const noexcept {
        return soundAlonePcName_;
    }

    const VideoCapabilities& videoCapabilities() const noexcept { return videoCaps_; }

    bool playSurfaceOpen() const noexcept;
    bool hasActiveScreenOrSound() const noexcept;
    QString playSurfaceConnectionId() const;
    QString playSurfaceTitle() const;
    QString playSurfaceStatus() const;
    QString playSurfaceStats() const;
    QVariantMap playWindowState() const;
    QVariantMap playTelemetryState() const;

    // View projections for Home Play cards and PcDetailPage Screen and sound.
    QVariantList playCards() const;
    QVariantList activeCastSessions() const;
    QVariantMap screenSectionFor(const QString& connectionId) const;

    // ── Protocol v8 Multi-Stream & Cast Overlay ──────────────────────────────
    bool supportsMultiStream(const QString& connectionId) const;
    void refreshMultiStreamState(const QString& connectionId);
    QVariantMap multiStreamStateFor(const QString& connectionId) const;
    void joinExistingStream(const QString& connectionId, const QString& streamId);
    void createVirtualStream(const QString& connectionId, const QString& appId = QString());
    void takeOverStream(const QString& connectionId, const QString& streamId,
                        const QString& appId = QString());
    void leaveMultiStream(const QString& connectionId, bool stopApp = false);
    void setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy);
    void setRosterPanicMute(const QString& connectionId, bool muted);
    void setCastOverlay(const QString& connectionId, const QString& mode);
    QString castOverlayModeFor(const QString& connectionId) const;

    // Whether the PC currently has a picture cast to a TV by this device (for
    // Forget confirmation) or by anyone (for Disconnect notice).
    QString castTvNameFor(const QString& connectionId) const;
    bool castSentBySelfFor(const QString& connectionId) const;

    // User acts (all translated through screenWriteFor M1 sparse deltas).
    void playApp(const QString& connectionId, const QString& appId);
    void showScreenHere(const QString& connectionId);
    void showScreenOn(const QString& connectionId, const QString& target);
    void stopScreen(const QString& connectionId);
    void toggleSoundHere(const QString& connectionId);
    void setSoundRoute(const QString& connectionId, const QString& route);
    void setLocalSoundMuted(const QString& connectionId, bool muted);
    void closeApp(const QString& connectionId, const QString& appId, bool force = false);
    void forceCloseApp(const QString& connectionId, const QString& appId);
    void dismissStillRunningBanner(const QString& connectionId);
    void refreshTargets(const QString& connectionId);
    void leavePlaySurface();
    void stopSoundAlone();
    void setPlaySurfaceVisible(bool visible);
    void setMainWindowVisible(bool visible);
    void cancelPendingPlay(const QString& connectionId);

    // ── D-100 Steam Deck / Linux Sleep/Resume Recovery (< 1.5 s) ─────────────
    void prepareForSleep();
    void resumeFromSleep();
    bool isReconnectingFromSleep() const noexcept { return sleepResumeActive_; }

    // ── D-101 Wake-on-LAN & Remote Sleep ─────────────────────────────────────
    bool wakePc(const QString& connectionId, const QString& andPlayAppId = QString());
    bool putPcToSleep(const QString& connectionId);
    bool canWakePc(const QString& connectionId) const;
    bool isWakingPc(const QString& connectionId) const;

    // ── D-103 3-Tier Stream Settings Cascade & Live Reconfigure ──────────────
    dish::screen::StreamQuickSettings quickSettings() const;
    void setQuickSettings(const dish::screen::StreamQuickSettings& settings);
    dish::screen::ResolvedStreamSettings resolvedStreamSettingsFor(const QString& pcId = QString(),
                                                                   const QString& appId = QString(),
                                                                   bool includeLive = false) const;
    std::optional<dish::screen::StreamSettingsOverride> pcStreamOverride(const QString& pcId) const;
    void setPcStreamOverride(const QString& pcId,
                             const dish::screen::StreamSettingsOverride& overrideVal);
    void resetPcStreamOverride(const QString& pcId);
    bool hasPcStreamOverride(const QString& pcId) const;

    std::optional<dish::screen::StreamSettingsOverride>
    gameStreamOverride(const QString& pcId, const QString& appId) const;
    void setGameStreamOverride(const QString& pcId, const QString& appId,
                               const dish::screen::StreamSettingsOverride& overrideVal);
    void resetGameStreamOverride(const QString& pcId, const QString& appId);
    bool hasGameStreamOverride(const QString& pcId, const QString& appId) const;

    std::optional<dish::screen::StreamSettingsOverride> liveSessionOverride() const {
        return liveSessionOverride_;
    }
    void applyLiveStreamSettings(const dish::screen::StreamSettingsOverride& patch);
    void resetLiveStreamSettings();
    bool saveLiveSettingsForGame();
    bool saveLiveSettingsForPc();
    void lowerBitrateForCongestion();
    void switchCodecToH264();

    // ── D-99 Game Mode vs. Desktop Mode & Full Desktop Input ─────────────────
    QString playInputMode() const; // "game" | "desktop"
    void setPlayInputMode(const QString& mode, bool userOverride = true);
    void togglePlayInputMode();
    void sendPlayKeyEvent(int qtKey, std::uint32_t qtModifiers, bool pressed,
                          bool autoRepeat = false, std::uint32_t nativeScanCode = 0U);
    void sendPlayTextCommit(const QString& text);
    void sendPlayClipboard(const QString& text);
    void sendPlayPointerAbs(double normX, double normY, std::uint8_t buttons, int wheelV = 0,
                            int wheelH = 0);
    void sendPlayPointerRel(int dx, int dy, std::uint8_t buttons, int wheelV = 0, int wheelH = 0,
                            bool includeButtons = true);
    void sendPlayMouseButton(std::uint8_t buttonMask, bool pressed, int moonlightBtn = 0);
    void sendPlaySpecialKey(const QString& chordId);
    void sendPlayGuideButton(const QString& connectionId = QString());
    void releaseAllPlayKeys();

    // ── D-104 Rich App Library & Thread-Safe Offline Artwork Cache ───────────
    void refreshAppLibrary(const QString& connectionId);
    bool isAppLibraryScanning(const QString& connectionId) const;
    QVariantList allAppsFor(const QString& connectionId) const;
    QByteArray cachedAppArt(const QString& connectionId, const QString& appId,
                            const QString& variant = QStringLiteral("cover")) const;
    void requestAppArt(const QString& connectionId, const QString& appId,
                       const QString& variant = QStringLiteral("cover"));

    // ── D-98 Moonlight First-Class Play Support ──────────────────────────────
    bool isSatellitePlayOpen() const noexcept {
        return activeStream_ != nullptr && activeStream_->hasVideo;
    }
    bool isMoonlightPlayOpen() const noexcept;
    void playMoonlightApp(const QString& hostUuid, const QString& appId,
                          const QString& appName = QString());

    // Stops any active picture/sound stream cleanly before teardown. Returns
    // true if an async stop request was dispatched to Satellite.
    bool shutdown(std::function<void()> onDispatchedDone = {});

    // Test hooks: headless ManualTest audio and direct access to active stream
    // state for verifying dynamic keep transitions and stall recovery.
    void setHeadlessAudioForTest(bool headless) noexcept { headlessAudioForTest_ = headless; }
    bool activeAudioRunningForTest() const noexcept {
        return activeStream_ != nullptr && activeStream_->audio != nullptr;
    }
    bool activeVideoRunningForTest() const noexcept {
        return activeStream_ != nullptr && activeStream_->decoder != nullptr;
    }
    std::uint32_t activeStreamIdForTest() const noexcept {
        return activeStream_ != nullptr ? activeStream_->streamId : 0U;
    }
    MprisSoundState mprisStateForTest() const noexcept { return mpris_.state(); }
    void pauseMprisForTest() { mpris_.handlePause(); }
    void tickStatsForTest() { onStatsTick(); }
    void tickHousekeepingForTest() { onHousekeepingTick(); }
    void enterSleepResumeWaitForTest(const QString& connId) {
        sleepResumeActive_ = true;
        sleepResumeWasMoonlight_ = false;
        sleepResumeConnId_ = connId;
        sleepResumeAppId_ = QStringLiteral("desktop");
        sleepResumeUntilMs_ = 999'999'999'999LL;
    }
    void setActivePlayContextForTest(const QString& connId, const QString& appId) {
        sleepResumeActive_ = true;
        sleepResumeWasMoonlight_ = false;
        sleepResumeConnId_ = connId;
        sleepResumeAppId_ = appId;
        sleepResumeUntilMs_ = 999'999'999'999LL;
    }

  Q_SIGNALS:
    void stateChanged();
    void statsChanged();
    void appArtReady(const QString& connectionId, const QStringList& appIds);
    void displayCapabilitiesChanged();
    void streamSettingsChanged();
    void raisePlayWindowRequested();

  private:
    struct PcRecord {
        models::ScreenStateDto lastState;
        bool hasScreenState = false;
        QList<models::ScreenAppDto> rememberedApps;
        QList<models::ScreenAppDto> libraryApps;
        bool offlineLibraryLoaded = false;
        QString libraryEtag;
        bool libraryScanning = false;
        // Protocol v8 Multi-Stream & Cast state
        QList<models::ScreenDisplayDto> displays;
        bool virtualDisplayAvailable = false;
        int maxVirtualDisplays = 0;
        int activeVirtualDisplays = 0;
        QList<models::MultiStreamInfoDto> multiStreams;
        QList<models::StreamRosterEntryDto> roster;
        bool isAdmin = false;
        bool panicMuteGuests = false;
        QString activeMultiStreamId;
        QString castOverlayMode = QStringLiteral("intro");
        QString lastRequestedCastTargetId;
        QString lastRequestedCastTargetName;
        std::optional<QString> pendingPlayAppId;
        std::optional<QString> wakePlayAppId;
        std::int64_t wakingUntilMs = 0;
        std::optional<QString> closingAppId;
        std::int64_t closingStartedMs = 0;
        std::optional<QString> stillRunningAppId;
        QString stillRunningAppName;
        std::int64_t stillRunningUntilMs = 0;
        std::int64_t soundFailedUntilMs = 0;
        std::int64_t soundOffUntilMs = 0;
        bool mutedLocally = false;
        models::CastTargetsDto castTargets;
        bool hasCastTargets = false;
        bool scanningTargets = false;
        bool targetFetchInFlight = false;
        dish::screen::PlayEndKind localPictureEnd = dish::screen::PlayEndKind::None;
        std::int64_t localEndingSinceMs = 0;
        bool grantedThisRun = false;
        bool grantWithdrawn = false;
        std::uint64_t lastSoundEndingEpoch = 0ULL;
        std::optional<std::uint32_t> lastRequestedEpoch;
        std::uint32_t writesInFlight = 0U;
    };

    struct DecoderCallbackContext {
        int receiverWakeFd = -1;
        ScreenSessionManager* manager = nullptr;
    };

    struct StreamDescriptorMetadata {
        dish::screen::ScreenCodec codec = dish::screen::ScreenCodec::Unknown;
        dish::screen::ScreenHdrProfile hdr = dish::screen::ScreenHdrProfile::Unknown;
        dish::screen::HostDisplayStrategy displayMode = dish::screen::HostDisplayStrategy::Unknown;
        dish::screen::HostDisplayStrategy strategyActive =
            dish::screen::HostDisplayStrategy::Unknown;
        dish::screen::HostSoundStrategy soundStrategyActive =
            dish::screen::HostSoundStrategy::Unknown;
        std::uint32_t virtualRefreshHz = 0U;
        std::uint32_t videoWidth = 0U;
        std::uint32_t videoHeight = 0U;
        bool softwareEncoder = false;
        std::string encoderBackend;
    };

    struct ActiveStream {
        QString connectionId;
        std::uint32_t streamId = 0U;
        bool hasVideo = false;
        bool hasAudio = false;
        bool releaseSent = false;
        std::uint32_t maxFrameBytes = 0U;
        QString videoCodec;
        QString videoChroma;
        QString captureStrategy;
        int videoWidth = 0;
        int videoHeight = 0;
        int videoFps = 0;
        bool videoHdr10 = false;
        int audioChannels = 0;
        StreamDescriptorMetadata metadata;
        struct LossSample {
            std::uint64_t shown = 0ULL;
            std::uint64_t lost = 0ULL;
        };
        std::array<LossSample, 5> lossHistory{};
        std::size_t lossHistoryCount = 0U;
        std::size_t lossHistoryHead = 0U;
        bool hasLossSample = false;
        double rollingLossPercent = 0.0;
        std::uint64_t startedUs = 0ULL;
        std::uint64_t lastStallFetchUs = 0ULL;
        int decoderWakeFd = -1;
        int audioWakeFd = -1;
        std::unique_ptr<DecoderCallbackContext> decoderCbCtx;
        std::unique_ptr<dish::screen::StreamClock> clock;
        std::unique_ptr<dish::screen::DecoderLink> decoderLink;
        std::unique_ptr<dish::screen::SoundLink> soundLink;
        std::unique_ptr<dish::screen::ViewerCounters> counters;
        std::unique_ptr<ScreenMediaReceiver> receiver;
        std::unique_ptr<ScreenVideoDecoder> decoder;
        std::unique_ptr<ScreenAudioOutput> audio;

        ~ActiveStream();
    };

    void onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch);
    void onPoolChanged();
    void onConnectionMigrated(const QString& oldId, const QString& newId);
    void onFrameEventReadable();
    void onHousekeepingTick();
    void onStatsTick();

    void fetchScreenState(const QString& connectionId);
    void applyScreenResponse(const QString& connectionId, const models::ScreenResponse& response,
                             bool fromSoundOnlyAct);
    void sendSparseWrite(const QString& connectionId, const dish::screen::SparseScreenWrite& write,
                         bool soundOnlyAct);
    void applyWriteFailure(const QString& connectionId, int httpStatus, const QString& errCode,
                           bool soundOnlyAct, bool videoAct);

    void reconcileStream(const QString& connectionId, const models::ScreenStateDto& state);
    void reconcileActiveStreamMedia(const QString& connectionId,
                                    const models::ScreenStateDto& state);
    void startStream(const QString& connectionId, const models::ScreenStreamDto& stream);
    bool startVideoDecoderOn(ActiveStream& active, const QString& connectionId,
                             const models::StreamVideoDto& video);
    void stopVideoDecoderOn(ActiveStream& active);
    bool startAudioOutputOn(ActiveStream& active, const QString& connectionId, bool hasVideo);
    void stopAudioOutputOn(ActiveStream& active);
    void stopActiveStream(bool clearExchange = true);
    void releaseOtherActiveStream(const QString& incomingConnId);
    void handleAudioDeviceLost();
    void handleFatalVideoDecoderFailure();
    void updateMprisState();
    void updateSoundAloneTrayState();
    void updatePictureWakeHold();
    void updateHousekeepingCadence();
    void updateActiveStreamMetadata(const QString& connectionId,
                                    const models::ScreenStateDto& state);
    void publishTelemetrySnapshot() noexcept;
    void syncRemoteCursorMailbox();
    void postSoundEndingToast(dish::screen::SoundEndNotice notice);

    dish::screen::ScreenSnapshot buildSnapshot(const QString& connectionId) const;
    std::optional<models::HostScreenCapabilitiesDto> hostScreenCapsFor(const QString& pcId) const;
    models::ViewerOfferDto buildViewerOffer(const QString& connectionId, int mediaPort) const;
    static QJsonObject
    serializeQuickSettingsJson(const dish::screen::ResolvedStreamSettings& resolved,
                               bool clientChroma444Supported);
    void dispatchLiveStreamChange(const dish::screen::ResolvedStreamSettings& before,
                                  const dish::screen::ResolvedStreamSettings& after);
    void onDisplayTopologyChanged();
    void hookScreenSignals(QScreen* screen);
    QString currentPlayAppId() const;
    QString pcDisplayName(const QString& connectionId) const;
    QString formatStatusText(const dish::screen::PlayStatus& status) const;
    QString formatFixLabel(dish::screen::PlayStatusKind kind, bool& tonal) const;
    static QString formatFixAction(dish::screen::PlayStatusKind kind);
    void notifyBindingsMade(const QString& connectionId,
                            const std::vector<BoundPadRecord>& boundPads);
    void notifySoundEnding(dish::screen::SoundEndNotice notice);
    void queueArtReadyNotification(const QString& connectionId, const QString& appId);
    void flushPendingArtReady();
    static QString offlineLibraryPathFor(const QString& connectionId);
    void ensureOfflineLibraryLoaded(const QString& connectionId, PcRecord& rec) const;
    void saveOfflineLibraryCache(const QString& connectionId,
                                 const QList<models::ScreenAppDto>& apps) const;
    void purgeOfflineLibraryCache(const QString& connectionId) const;
    void applyMultiStreamResponse(const QString& connectionId,
                                  const models::MultiStreamResponseDto& resp);

    net::WifiConnectionManager* wifi_ = nullptr;
    DishNotifications* notifications_ = nullptr;
    PriorityRequester* priority_ = nullptr;
    moon::MoonlightManager* moonlight_ = nullptr;
    StreamQuickSettingsStore* quickSettingsStore_ = nullptr;
    HostHooks hooks_;

    QString activeMoonlightHostUuid_;
    QString activeMoonlightAppId_;
    QString activeMoonlightAppName_;
    QString activeStreamAppId_;
    QPointer<QScreen> activePlayScreen_;
    std::optional<dish::screen::StreamSettingsOverride> liveSessionOverride_;
    QString reconfigureStatus_; // "" | "applying" | "switching"
    QString reconfigureNotice_;
    std::int64_t reconfigureStartedMs_ = 0;
    std::int64_t reconfigureNoticeUntilMs_ = 0;
    QString playInputMode_ = QStringLiteral("game");
    bool playInputModeUserOverride_ = false;
    std::uint16_t playInputSeq_ = 0U;
    std::uint8_t playPointerButtons_ = 0U;

    bool sleepResumeActive_ = false;
    QString sleepResumeConnId_;
    QString sleepResumeAppId_;
    bool sleepResumeWasMoonlight_ = false;
    std::int64_t sleepResumeUntilMs_ = 0;
    std::uint32_t lastSyncedCursorVer_ = 0U;

    std::shared_ptr<AppArtCache> artCache_;
    QSet<QString> artInFlight_;
    QHash<QString, QSet<QString>> pendingArtReady_;
    QTimer artNotifyTimer_;
    QSet<std::uint16_t> heldMoonlightKeys_;
    std::uint32_t clipboardTransferId_ = 0U;

    dish::screen::ViewerIdentity identity_;
    VideoCapabilities videoCaps_;
    int mediaSockFd_ = -1;
    VideoFrameExchange frameExchange_;
    dish::screen::ScreenTelemetryMailbox telemetryMailbox_;
    int frameNotifyFd_ = -1;
    std::unique_ptr<QSocketNotifier> frameNotifier_;
    std::function<void()> frameWakeCallback_;
    ScreenMpris mpris_;

    QHash<QString, PcRecord> records_;
    std::unique_ptr<ActiveStream> activeStream_;
    QString pausedSoundConnectionId_;

    bool playSurfaceVisible_ = false;
    bool mainWindowVisible_ = true;
    bool userLocalSoundMuted_ = false;
    bool headlessAudioForTest_ = false;
    bool hadFirstFrame_ = false;
    bool viewerStalled_ = false;
    bool cannotCapture_ = false;
    bool endFetchDispatched_ = false;
    std::int64_t lastFrameMs_ = 0;
    dish::screen::SoundEndNotice pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    std::int64_t pendingSoundEndAtMs_ = 0;
    bool lastPictureAwake_ = false;
    arch::Observable<bool> screenPictureAwake_{false};
    arch::Observable<std::string> soundAlonePcName_{std::string{}};

    QTimer housekeepingTimer_;
    QTimer statsTimer_;
};

} // namespace dish::source::screen
