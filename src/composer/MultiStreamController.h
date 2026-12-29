// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Top-level composer coordinating Protocol 6/7/8 screen, sound, Cast, Moonlight
// Play, and Multi-Stream sessions across paired PCs. Composes the 5 sibling
// composer collaborators (MediaPipelineSupervisor, AudioVideoSettingsController,
// AppLibraryCoordinator, InputOwnershipCoordinator, PowerLifecycleBridge) and
// drives the pure MultiStreamSessionReducer.
// Strictly pure composer layer: ZERO tr(), ZERO QVariantMap, ZERO QML imports.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenDecisions.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace dish::input {
class GamepadInputProcessor;
} // namespace dish::input

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source {
class PriorityRequester;
class StreamQuickSettingsStore;
namespace moon {
class MoonlightManager;
}
namespace nav {
class GamepadNavBridge;
}
} // namespace dish::source

namespace dish::composer {

struct BoundPadRecord {
    QString slotId;
    QString name;
};

struct PcRecordView {
    QString connectionId;
    QString name;
    QString address;
    bool live = false;
    bool isMoonlight = false;
    QString moonlightVendor;
    bool moonlightDiscovered = false;
    QString moonlightMacAddress;
    QString moonlightLastAppId;
    QString moonlightLastAppName;
    bool screenGrantedNow = false;
    bool grantedThisRun = false;
    bool rememberedGranted = false;
    bool hasScreenState = false;
    models::ScreenStateDto lastState;
    QList<models::ScreenAppDto> rememberedApps;
    std::optional<QString> closingAppId;
    std::optional<QString> stillRunningAppId;
    QString stillRunningAppName;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool mutedLocally = false;
    models::CastTargetsDto castTargets;
    bool hasCastTargets = false;
    bool scanningTargets = false;
    QString castOverlayMode;
    bool supportsMultiStream = false;
    reducer::MultiStreamPcState msState;
    reducer::DerivedPlayCta cta;
    QList<models::ScreenDisplayDto> displays;
    models::VirtualDisplayDriverDto vdd;
    QList<models::MultiStreamInfoDto> multiStreams;
    QList<models::MultiStreamSessionSummaryDto> sessions;
    QList<models::StreamRosterEntryDto> roster;
    QString activeMultiStreamId;
    bool isAdmin = false;
    bool panicMuteGuests = false;
    bool hasOtherViewer = false;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    int activeViewerCount = 0;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    bool canWake = false;
    bool waking = false;
    dish::screen::ScreenSnapshot snapshot;
    dish::screen::PlayStatus playStatus;
    dish::screen::PlayCardActions playActions;
    dish::screen::ScreenGrantVerdict grantVerdict = dish::screen::ScreenGrantVerdict::NotConnected;
};

struct ActivePlayView {
    bool open = false;
    bool isMoonlight = false;
    bool isSatellite = false;
    bool reconnecting = false;
    QString connectionId;
    QString pcName;
    QString appId;
    QString appKind;
    QString appName;
    bool appIsDesktop = true;
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool mutedLocally = false;
    bool userLocalSoundMuted = false;
    bool hostSoundSupported = true;
    bool audioReceiving = false;
    bool soundPlaying = false;
    QString soundBackend;
    int soundChannels = 0;
    int soundCapturedChannels = 0;
    int soundBitrateKbps = 0;
    QString soundStrategyActive;
    bool soundStrategyLockedByHost = false;
    bool soundRecovering = false;
    double hostSoundPeriodMs = 0.0;
    QString soundOutputName;
    int soundMaxChannels = 2;
    int soundWaitingFrames = 0;
    int soundWantedFrames = 0;
    int soundUnderruns = 0;
    QString audioPlace;
    QString audioCastName;
    QString audioRoute;
    dish::screen::PlayPillSoundAction pillSoundAction = dish::screen::PlayPillSoundAction::None;
    bool hdrActive = false;
    int hdrMaxLuminanceNits = 1000;
    int hdrMinLuminanceTenThousandths = 0;
    int hdrMaxCll = 0;
    int hdrMaxFall = 0;
    QString codec;
    QString captureStrategy;
    QString inputMode;
    bool cursorSeparate = false;
    bool supportsMultiStream = false;
    QString activeMultiStreamId;
    int viewerCount = 0;
    bool isAdmin = false;
    bool panicMuteGuests = false;
    QString reconfigureStatus;
    ReconfigureNoticeKind reconfigureNoticeKind = ReconfigureNoticeKind::None;
    QString diagnosticKind;
    dish::screen::TelemetryHudInput telemetryInput;
};

class MultiStreamController : public QObject {
    Q_OBJECT

  public:
    struct HostHooks {
        std::function<std::vector<BoundPadRecord>(const QString& connectionId)> bindUnboundPads;
        std::function<void(const std::vector<QString>& slotIds)> unbindPads;
        std::function<void()> raiseWindow;
    };

    MultiStreamController(net::WifiConnectionManager* wifi, source::PriorityRequester* priority,
                          HostHooks hooks = {}, QObject* parent = nullptr,
                          source::moon::MoonlightManager* moonlight = nullptr,
                          source::StreamQuickSettingsStore* quickSettings = nullptr,
                          input::GamepadInputProcessor* processor = nullptr,
                          source::nav::GamepadNavBridge* gamepadNav = nullptr);
    ~MultiStreamController() override;

    MultiStreamController(const MultiStreamController&) = delete;
    MultiStreamController& operator=(const MultiStreamController&) = delete;

    // Accessors to the 5 composed collaborators.
    MediaPipelineSupervisor& media() noexcept { return media_; }
    const MediaPipelineSupervisor& media() const noexcept { return media_; }
    AudioVideoSettingsController& settings() noexcept { return settings_; }
    const AudioVideoSettingsController& settings() const noexcept { return settings_; }
    AppLibraryCoordinator& library() noexcept { return library_; }
    const AppLibraryCoordinator& library() const noexcept { return library_; }
    InputOwnershipCoordinator& input() noexcept { return input_; }
    const InputOwnershipCoordinator& input() const noexcept { return input_; }
    PowerLifecycleBridge& power() noexcept { return power_; }
    const PowerLifecycleBridge& power() const noexcept { return power_; }

    // Convenience accessors shared with AppModel, QmlEntryPoint & tests.
    source::screen::VideoFrameExchange* frameExchange() noexcept { return media_.frameExchange(); }
    std::shared_ptr<source::screen::AppArtCache> artCache() const noexcept {
        return library_.artCache();
    }
    const dish::screen::ScreenTelemetryMailbox& telemetryMailbox() const noexcept {
        return media_.telemetryMailbox();
    }
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const {
        return media_.telemetrySnapshot();
    }
    const arch::Observable<bool>& screenPictureAwake() const noexcept {
        return media_.screenPictureAwake();
    }
    const arch::Observable<std::string>& soundAlonePcName() const noexcept {
        return media_.soundAlonePcName();
    }
    const source::screen::VideoCapabilities& videoCapabilities() const noexcept {
        return media_.videoCapabilities();
    }

    bool isSatellitePlayOpen() const noexcept { return media_.hasActiveVideo(); }
    bool isMoonlightPlayOpen() const noexcept;
    bool playSurfaceOpen() const noexcept;
    bool hasActiveScreenOrSound() const noexcept;
    QString playSurfaceConnectionId() const;
    QString currentPlayAppId() const;
    QString pcDisplayName(const QString& connectionId) const;

    // Typed view builders (consumed by PlayUiController — ZERO QVariantMap here!).
    std::vector<PcRecordView> knownPcViews() const;
    std::optional<PcRecordView> pcViewFor(const QString& connectionId) const;
    ActivePlayView activePlayView() const;
    std::vector<LibraryAppItem> sortedAppsFor(const QString& connectionId) const;
    dish::screen::HostPipelineDecision hostPipelineFor(const QString& connectionId) const;

    QString castTvNameFor(const QString& connectionId) const;
    bool castSentBySelfFor(const QString& connectionId) const;
    QString castOverlayModeFor(const QString& connectionId) const;
    bool supportsMultiStream(const QString& connectionId) const;

    // Protocol v6/v8 actions.
    void refreshMultiStreamState(const QString& connectionId);
    void joinExistingStream(const QString& connectionId, const QString& streamOrDisplayId);
    void createVirtualStream(const QString& connectionId, const QString& appId = QString());
    void createStreamOnPhysicalDisplay(const QString& connectionId, const QString& displayId,
                                       const QString& appId = QString());
    void takeOverStream(const QString& connectionId, const QString& streamId,
                        const QString& appId = QString());
    void leaveMultiStream(const QString& connectionId, bool stopApp = false);
    void setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy);
    void setRosterPanicMute(const QString& connectionId, bool muted);
    void setCastOverlay(const QString& connectionId, const QString& mode);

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

    void playMoonlightApp(const QString& hostUuid, const QString& appId,
                          const QString& appName = QString());
    void lowerBitrateForCongestion();
    void switchCodecToH264();
    void unbindPads(const std::vector<QString>& slotIds) {
        if (hooks_.unbindPads) { hooks_.unbindPads(slotIds); }
    }

    // Delegates for tests & AppModel convenience.
    void refreshAppLibrary(const QString& connectionId);
    bool shutdown(std::function<void()> onDispatchedDone = {});
    void setHeadlessAudioForTest(bool headless) noexcept {
        media_.setHeadlessAudioForTest(headless);
    }
    bool activeAudioRunningForTest() const noexcept {
        return media_.activeStream() != nullptr && media_.activeStream()->audio != nullptr;
    }
    bool activeVideoRunningForTest() const noexcept {
        return media_.activeStream() != nullptr && media_.activeStream()->decoder != nullptr;
    }
    std::uint32_t activeStreamIdForTest() const noexcept {
        return media_.activeStream() != nullptr ? media_.activeStream()->streamId : 0U;
    }
    source::screen::MprisSoundState mprisStateForTest() const noexcept {
        return media_.mprisState();
    }
    void pauseMprisForTest() { media_.pauseMprisForTest(); }
    void tickStatsForTest() { media_.tickStats(); }
    void tickHousekeepingForTest() { onHousekeepingTick(); }
    void enterSleepResumeWaitForTest(const QString& connId,
                                     const QString& appId = QStringLiteral("desktop")) {
        power_.enterSleepResumeWaitForTest(connId, appId);
    }

    // Helpers exposed for unit tests.
    dish::screen::ScreenSnapshot buildSnapshot(const QString& connectionId) const;
    reducer::MultiStreamPcState buildMultiStreamPcState(const QString& connectionId) const;
    void applyMultiStreamResponseForTest(const QString& connectionId,
                                         const models::MultiStreamResponseDto& resp) {
        applyMultiStreamResponse(connectionId, resp);
    }
    void applyScreenResponseForTest(const QString& connectionId,
                                    const models::ScreenResponse& resp) {
        applyScreenResponse(connectionId, resp, false);
    }

  Q_SIGNALS:
    void stateChanged();
    void statsChanged();
    void appArtReady(const QString& connectionId, const QStringList& appIds);
    void displayCapabilitiesChanged();
    void streamSettingsChanged();
    void raisePlayWindowRequested();

    // Pure typed domain events for PlayUiController (which localizes via tr()).
    void bindingsMade(const QString& connectionId, const QString& pcName,
                      const std::vector<dish::composer::BoundPadRecord>& boundPads);
    void soundEndedNotice(dish::screen::SoundEndNotice notice);
    void castTargetUnavailable(const QString& targetName);
    void multiStreamErrorOccurred(const QString& connectionId,
                                  dish::reducer::MultiStreamErrorKind kind,
                                  const QString& fallbackDisplayId, const QString& installedVersion,
                                  const QString& bundledVersion);
    void hostSleepCompleted(const QString& connectionId, dish::composer::HostSleepOutcome outcome);
    void adminStoppedStream(const QString& connectionId, const QString& pcName);

  private:
    struct PcRecord {
        models::ScreenStateDto lastState;
        bool hasScreenState = false;
        QList<models::ScreenAppDto> rememberedApps;
        // Protocol v8 Multi-Stream & Cast state
        QList<models::ScreenDisplayDto> displays;
        models::VirtualDisplayDriverDto vdd;
        bool virtualDisplayAvailable = false;
        int maxVirtualDisplays = 0;
        int activeVirtualDisplays = 0;
        int activeViewerCount = 0;
        int activeVideoStreams = 0;
        int otherActiveVideoStreams = 0;
        bool canJoinActiveStream = false;
        bool canStartSeparateScreen = false;
        bool canCreateVirtualDisplay = false;
        bool hasUnusedPhysicalDisplay = false;
        QString separateScreenReason;
        QString virtualDisplayUnavailableReason;
        QString callerRole = QStringLiteral("guest");
        QList<models::MultiStreamInfoDto> multiStreams;
        QList<models::MultiStreamSessionSummaryDto> sessions;
        QList<models::StreamRosterEntryDto> roster;
        bool isAdmin = false;
        bool panicMuteGuests = false;
        QString activeMultiStreamId;
        std::int64_t activeMultiStreamCreatedAtMs = 0;
        QString activeMultiStreamDisplayId;
        bool activeMultiStreamHasVideo = false;
        bool activeMultiStreamHasAudio = false;
        QString activeMultiStreamAudioRoute;
        QString activeMultiStreamInputPolicy;
        QString castOverlayMode = QStringLiteral("intro");
        QString lastRequestedCastTargetId;
        QString lastRequestedCastTargetName;
        std::optional<QString> pendingPlayAppId;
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

    void onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch);
    void onPoolChanged();
    void onConnectionMigrated(const QString& oldId, const QString& newId);
    void onHousekeepingTick();
    void onLiveSettingsChanged(const dish::screen::ResolvedStreamSettings& before,
                               const dish::screen::ResolvedStreamSettings& after);

    void fetchScreenState(const QString& connectionId);
    void applyScreenResponse(const QString& connectionId, const models::ScreenResponse& resp,
                             bool fromSoundOnlyAct);
    void applyMultiStreamList(const QString& connectionId,
                              const models::MultiStreamListResponseDto& ms);
    void applyMultiStreamResponse(const QString& connectionId,
                                  const models::MultiStreamResponseDto& resp);
    void sendSparseWrite(const QString& connectionId, const dish::screen::SparseScreenWrite& write,
                         bool soundOnlyAct);
    void applyWriteFailure(const QString& connectionId, int httpStatus, const QString& errCode,
                           bool soundOnlyAct, bool videoAct);

    void reconcileStream(const QString& connectionId, const models::ScreenStateDto& state);
    void startStreamFromDto(const QString& connectionId, const models::ScreenStreamDto& stream);
    void releaseOtherActiveStream(const QString& incomingConnId);
    void handleAudioDeviceLost(const QString& connectionId, bool soundAlone);
    void handleFatalVideoDecoderFailure(const QString& connectionId);
    void handleStreamEndedOnWire(const QString& connectionId, std::uint8_t reasonWire);
    void updateHousekeepingCadence();
    void emitSoundEnding(dish::screen::SoundEndNotice notice);
    void fillPcView(PcRecordView& view, const QString& id, const QString& name,
                    const QString& address, bool live) const;

    net::WifiConnectionManager* wifi_ = nullptr;
    source::PriorityRequester* priority_ = nullptr;
    source::moon::MoonlightManager* moonlight_ = nullptr;
    HostHooks hooks_;

    // Plain state and power_ outlive media_ / settings_ / library_ / input_ so
    // reverse member destruction never tears down state referenced by media_ or
    // its siblings before they finish stopping.
    QHash<QString, PcRecord> records_;
    QString activeMoonlightHostUuid_;
    QString activeMoonlightAppId_;
    QString activeMoonlightAppName_;
    QString activeStreamAppId_;
    bool mainWindowVisible_ = true;
    dish::screen::SoundEndNotice pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    std::int64_t pendingSoundEndAtMs_ = 0;

    PowerLifecycleBridge power_;
    MediaPipelineSupervisor media_;
    AudioVideoSettingsController settings_;
    AppLibraryCoordinator library_;
    InputOwnershipCoordinator input_;

    QTimer housekeepingTimer_;
};

} // namespace dish::composer
