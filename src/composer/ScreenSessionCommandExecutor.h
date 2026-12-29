// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Executes Protocol 6/7/8 screen, sound, Cast, and Multi-Stream REST mutations
// (POST /api/screen, POST/PATCH/DELETE /api/screen/streams, live quick-settings
// patching, app close) over IScreenControlTransport.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/CastSessionCoordinator.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MoonlightPlayCoordinator.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionRegistry.h"
#include "composer/StreamLifecycleReconciler.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenDecisions.h"
#include "source/screen/IScreenControlTransport.h"

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::composer {

class ScreenSessionCommandExecutor : public QObject {
    Q_OBJECT

  public:
    struct Callbacks {
        std::function<std::vector<BoundPadRecord>(const QString& connId)> bindUnboundPads;
        std::function<QString()> currentPlayAppId;
        std::function<void(const QString& appId)> setActiveStreamAppId;
        std::function<QString(const QString& connId)> pcDisplayName;
        std::function<void()> onActivePlaybackChanged;
        std::function<QString()> acceptLanguage;
    };

    ScreenSessionCommandExecutor(net::WifiConnectionManager* wifi,
                                 source::screen::IScreenControlTransport* transport,
                                 ScreenSessionRegistry* registry, CastSessionCoordinator* cast,
                                 MoonlightPlayCoordinator* moonlightPlay,
                                 MediaPipelineSupervisor* media,
                                 AudioVideoSettingsController* settings,
                                 InputOwnershipCoordinator* input, PowerLifecycleBridge* power,
                                 StreamLifecycleReconciler* reconciler, QObject* parent = nullptr);
    ~ScreenSessionCommandExecutor() override = default;

    ScreenSessionCommandExecutor(const ScreenSessionCommandExecutor&) = delete;
    ScreenSessionCommandExecutor& operator=(const ScreenSessionCommandExecutor&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    void clearCallbacks() noexcept { callbacks_ = {}; }

    void sendSparseWrite(const QString& connectionId, const dish::screen::SparseScreenWrite& write,
                         bool soundOnlyAct);
    void applyLiveSettingsChange(const dish::screen::ResolvedStreamSettings& before,
                                 const dish::screen::ResolvedStreamSettings& after);
    void applyMultiStreamResponse(const QString& connectionId,
                                  const models::MultiStreamResponseDto& resp);

    void joinExistingStream(const QString& connectionId, const QString& streamOrDisplayId);
    void createVirtualStream(const QString& connectionId, const QString& appId);
    void createStreamOnPhysicalDisplay(const QString& connectionId, const QString& displayId,
                                       const QString& appId);
    void takeOverStream(const QString& connectionId, const QString& streamId, const QString& appId);
    void leaveMultiStream(const QString& connectionId, bool stopApp);
    void setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy);
    void setRosterPanicMute(const QString& connectionId, bool muted);

    void playApp(const QString& connectionId, const QString& appId);
    void showScreenHere(const QString& connectionId);
    void showScreenOn(const QString& connectionId, const QString& target);
    void stopScreen(const QString& connectionId);
    void toggleSoundHere(const QString& connectionId);
    void setSoundRoute(const QString& connectionId, const QString& route);
    void setLocalSoundMuted(const QString& connectionId, bool muted);
    void closeApp(const QString& connectionId, const QString& appId, bool force);
    void leavePlaySurface();
    void stopSoundAlone();
    void playMoonlightApp(const QString& hostUuid, const QString& appId, const QString& appName);
    void lowerBitrateForCongestion(const QString& activePc, const QString& activeApp, bool open);
    void switchCodecToH264(const QString& activePc, const QString& activeApp, bool open);

  Q_SIGNALS:
    void stateChanged();
    void statsChanged();
    void raisePlayWindowRequested();
    void bindingsMade(const QString& connectionId, const QString& pcName,
                      const std::vector<dish::composer::BoundPadRecord>& boundPads);
    void multiStreamErrorOccurred(const QString& connectionId,
                                  dish::reducer::MultiStreamErrorKind kind,
                                  const QString& fallbackDisplayId, const QString& installedVersion,
                                  const QString& bundledVersion);

  private:
    QString lang() const;
    dish::screen::ScreenSnapshot snapshotFor(const QString& connectionId) const;
    void applyLiveSessionMode(const QString& connId,
                              const dish::screen::ResolvedStreamSettings& before,
                              const dish::screen::ResolvedStreamSettings& after);
    void applyResponseToRegistry(const QString& connectionId, const models::ScreenResponse& resp,
                                 bool soundOnlyAct);

    net::WifiConnectionManager* wifi_ = nullptr;
    source::screen::IScreenControlTransport* transport_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
    CastSessionCoordinator* cast_ = nullptr;
    MoonlightPlayCoordinator* moonlightPlay_ = nullptr;
    MediaPipelineSupervisor* media_ = nullptr;
    AudioVideoSettingsController* settings_ = nullptr;
    InputOwnershipCoordinator* input_ = nullptr;
    PowerLifecycleBridge* power_ = nullptr;
    StreamLifecycleReconciler* reconciler_ = nullptr;
    Callbacks callbacks_;
};

} // namespace dish::composer
