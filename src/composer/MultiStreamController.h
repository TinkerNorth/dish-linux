// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin streaming orchestrator coordinating Protocol 6/7/8 screen, sound, Cast,
// Moonlight Play, and Multi-Stream sessions over sibling composer collaborators.
// Strictly pure composer layer: ZERO tr(), ZERO QVariantMap, ZERO QtGui/QML.

#pragma once

#include "architecture/Observable.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/CastSessionCoordinator.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MoonlightPlayCoordinator.h"
#include "composer/MultiStreamTypes.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionCommandExecutor.h"
#include "composer/ScreenSessionRegistry.h"
#include "composer/StreamLifecycleReconciler.h"
#include "source/screen/IScreenControlTransport.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dish::input {
class GamepadInputProcessor;
}
namespace dish::net {
class WifiConnectionManager;
}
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

class MultiStreamController : public QObject {
    Q_OBJECT

  public:
    struct HostHooks {
        std::function<std::vector<BoundPadRecord>(const QString& connectionId)> bindUnboundPads;
        std::function<void(const std::vector<QString>& slotIds)> unbindPads;
        std::function<void()> raiseWindow;
    };

    // Flat DI bundle used by AppModel (H8) and fast unit tests over fakes.
    struct Dependencies {
        net::WifiConnectionManager* wifi = nullptr;
        source::screen::IScreenControlTransport* transport = nullptr;
        source::moon::MoonlightManager* moonlight = nullptr;
        ScreenSessionRegistry* registry = nullptr;
        CastSessionCoordinator* cast = nullptr;
        MoonlightPlayCoordinator* moonlightPlay = nullptr;
        MediaPipelineSupervisor* media = nullptr;
        AudioVideoSettingsController* settings = nullptr;
        AppLibraryCoordinator* library = nullptr;
        InputOwnershipCoordinator* input = nullptr;
        PowerLifecycleBridge* power = nullptr;
        StreamLifecycleReconciler* reconciler = nullptr;
        ScreenSessionCommandExecutor* executor = nullptr;
        arch::Observable<ActivePlayTarget>* activePlayTarget = nullptr;
        HostHooks hooks;
    };

    explicit MultiStreamController(Dependencies deps, QObject* parent = nullptr);

    // Self-hosting convenience constructor for existing loopback integration tests.
    MultiStreamController(net::WifiConnectionManager* wifi, source::PriorityRequester* priority,
                          HostHooks hooks = {}, QObject* parent = nullptr,
                          source::moon::MoonlightManager* moonlight = nullptr,
                          source::StreamQuickSettingsStore* quickSettings = nullptr,
                          input::GamepadInputProcessor* processor = nullptr,
                          source::nav::GamepadNavBridge* gamepadNav = nullptr);
    ~MultiStreamController() override;

    MultiStreamController(const MultiStreamController&) = delete;
    MultiStreamController& operator=(const MultiStreamController&) = delete;

    MediaPipelineSupervisor& media() noexcept { return *media_; }
    const MediaPipelineSupervisor& media() const noexcept { return *media_; }
    AudioVideoSettingsController& settings() noexcept { return *settings_; }
    const AudioVideoSettingsController& settings() const noexcept { return *settings_; }
    AppLibraryCoordinator& library() noexcept { return *library_; }
    const AppLibraryCoordinator& library() const noexcept { return *library_; }
    InputOwnershipCoordinator& input() noexcept { return *input_; }
    const InputOwnershipCoordinator& input() const noexcept { return *input_; }
    PowerLifecycleBridge& power() noexcept { return *power_; }
    const PowerLifecycleBridge& power() const noexcept { return *power_; }
    ScreenSessionRegistry& registry() noexcept { return *registry_; }
    const ScreenSessionRegistry& registry() const noexcept { return *registry_; }
    CastSessionCoordinator& cast() noexcept { return *cast_; }
    const CastSessionCoordinator& cast() const noexcept { return *cast_; }
    MoonlightPlayCoordinator& moonlightPlay() noexcept { return *moonlightPlay_; }
    const MoonlightPlayCoordinator& moonlightPlay() const noexcept { return *moonlightPlay_; }

    source::screen::VideoFrameExchange* frameExchange() noexcept { return media_->frameExchange(); }
    const source::screen::VideoFrameExchange* frameExchange() const noexcept {
        return media_->frameExchange();
    }
    std::shared_ptr<source::screen::AppArtCache> artCache() const noexcept {
        return library_->artCache();
    }
    const dish::screen::ScreenTelemetryMailbox& telemetryMailbox() const noexcept {
        return media_->telemetryMailbox();
    }
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const {
        return media_->telemetrySnapshot();
    }
    const arch::Observable<bool>& screenPictureAwake() const noexcept {
        return media_->screenPictureAwake();
    }
    const arch::Observable<std::string>& soundAlonePcName() const noexcept {
        return media_->soundAlonePcName();
    }
    const source::screen::VideoCapabilities& videoCapabilities() const noexcept {
        return media_->videoCapabilities();
    }

    bool isSatellitePlayOpen() const noexcept { return media_->hasActiveVideo(); }
    bool isMoonlightPlayOpen() const noexcept { return moonlightPlay_->isPlayOpen(); }
    bool playSurfaceOpen() const noexcept;
    bool hasActiveScreenOrSound() const noexcept;
    QString playSurfaceConnectionId() const;
    QString currentPlayAppId() const;
    QString pcDisplayName(const QString& connectionId) const;

    std::vector<PcRecordView> knownPcViews() const;
    std::optional<PcRecordView> pcViewFor(const QString& connectionId) const;
    ActivePlayView activePlayView() const;
    std::vector<LibraryAppItem> sortedAppsFor(const QString& connectionId) const;
    dish::screen::HostPipelineDecision hostPipelineFor(const QString& connectionId) const;

    QString castTvNameFor(const QString& id) const { return cast_->castTvNameFor(id); }
    bool castSentBySelfFor(const QString& id) const { return cast_->castSentBySelfFor(id); }
    QString castOverlayModeFor(const QString& id) const { return cast_->castOverlayModeFor(id); }
    bool supportsMultiStream(const QString& id) const { return registry_->supportsMultiStream(id); }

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
    void setPlaySurfaceVisible(bool visible) { media_->setPlaySurfaceVisible(visible); }
    void setMainWindowVisible(bool visible) { registry_->setMainWindowVisible(visible); }
    void cancelPendingPlay(const QString& id) { registry_->cancelPendingPlay(id); }

    void playMoonlightApp(const QString& hostUuid, const QString& appId,
                          const QString& appName = QString());
    void lowerBitrateForCongestion();
    void switchCodecToH264();
    void unbindPads(const std::vector<QString>& slotIds) {
        if (hooks_.unbindPads) { hooks_.unbindPads(slotIds); }
    }

    void refreshAppLibrary(const QString& connectionId);
    bool shutdown(std::function<void()> onDispatchedDone = {});

    // Integration-test hooks preserved for existing loopback test suites.
    void setHeadlessAudioForTest(bool headless) noexcept {
        media_->setHeadlessAudioForTest(headless);
    }
    bool activeAudioRunningForTest() const noexcept {
        return media_->activeStream() != nullptr && media_->activeStream()->audio != nullptr;
    }
    bool activeVideoRunningForTest() const noexcept {
        return media_->activeStream() != nullptr && media_->activeStream()->decoder != nullptr;
    }
    std::uint32_t activeStreamIdForTest() const noexcept {
        return media_->activeStream() != nullptr ? media_->activeStream()->streamId : 0U;
    }
    source::screen::MprisSoundState mprisStateForTest() const noexcept {
        return media_->mprisState();
    }
    void pauseMprisForTest() { media_->pauseMprisForTest(); }
    void tickStatsForTest() { media_->tickStats(); }
    void tickHousekeepingForTest() { onHousekeepingTick(); }
    void enterSleepResumeWaitForTest(const QString& connId,
                                     const QString& appId = QStringLiteral("desktop")) {
        power_->enterSleepResumeWaitForTest(connId, appId);
    }

    dish::screen::ScreenSnapshot buildSnapshot(const QString& connectionId) const;
    reducer::MultiStreamPcState buildMultiStreamPcState(const QString& connectionId) const;
    void applyMultiStreamResponseForTest(const QString& connectionId,
                                         const models::MultiStreamResponseDto& resp);
    void applyScreenResponseForTest(const QString& connectionId,
                                    const models::ScreenResponse& resp);

  Q_SIGNALS:
    void stateChanged();
    void statsChanged();
    void appArtReady(const QString& connectionId, const QStringList& appIds);
    void displayCapabilitiesChanged();
    void streamSettingsChanged();
    void raisePlayWindowRequested();
    void bindingsMade(const QString& connectionId, const QString& pcName,
                      const std::vector<dish::composer::BoundPadRecord>& boundPads);
    void soundEndedNotice(dish::screen::SoundEndNotice notice);
    void castTargetUnavailable(const QString& targetName);
    void multiStreamErrorOccurred(const QString& connectionId,
                                  dish::reducer::MultiStreamErrorKind kind,
                                  const QString& fallbackDisplayId, const QString& installedVersion,
                                  const QString& bundledVersion);
    void hostSleepCompleted(const QString& connectionId, dish::composer::HostSleepOutcome outcome);
    void wakeTimedOut(const QString& connectionId, const QString& pcName);
    void adminStoppedStream(const QString& connectionId, const QString& pcName);

  private:
    struct OwnedBundle;

    void init();
    void bindCollaboratorCallbacks();
    void connectSignals();
    void syncActivePlayTarget();
    void stopAllLocalPlayback(bool clearExchange);
    void onPoolChanged();
    void onConnectionMigrated(const QString& oldId, const QString& newId);
    void onHousekeepingTick();
    void updateHousekeepingCadence();

    std::unique_ptr<OwnedBundle> owned_;
    net::WifiConnectionManager* wifi_ = nullptr;
    source::screen::IScreenControlTransport* transport_ = nullptr;
    source::moon::MoonlightManager* moonlight_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
    CastSessionCoordinator* cast_ = nullptr;
    MoonlightPlayCoordinator* moonlightPlay_ = nullptr;
    MediaPipelineSupervisor* media_ = nullptr;
    AudioVideoSettingsController* settings_ = nullptr;
    AppLibraryCoordinator* library_ = nullptr;
    InputOwnershipCoordinator* input_ = nullptr;
    PowerLifecycleBridge* power_ = nullptr;
    StreamLifecycleReconciler* reconciler_ = nullptr;
    ScreenSessionCommandExecutor* executor_ = nullptr;
    arch::Observable<ActivePlayTarget>* activePlayTarget_ = nullptr;
    HostHooks hooks_;

    QString activeStreamAppId_;
    QTimer housekeepingTimer_;
};

} // namespace dish::composer
