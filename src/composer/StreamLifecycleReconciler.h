// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Reconciles host ScreenStateDto updates against MediaPipelineSupervisor,
// enforcing MS-LIN-01 HTTP 201 grace immunity, ERR-WIRE-13 AdminStopped
// StayDown, fatal decoder fallback, and single-active-stream handoff.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MoonlightPlayCoordinator.h"
#include "composer/ScreenSessionRegistry.h"
#include "core/screen/ScreenDecisions.h"
#include "source/screen/IScreenControlTransport.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::composer {

class StreamLifecycleReconciler : public QObject {
    Q_OBJECT

  public:
    struct Callbacks {
        std::function<void(const QString& connId, const dish::screen::SparseScreenWrite& write,
                           bool soundOnlyAct)>
            sendSparseWrite;
        std::function<void()> onActivePlaybackChanged;
        std::function<void()> clearActiveStreamAppId;
        std::function<QString(const QString& connId)> pcDisplayName;
        std::function<QString()> acceptLanguage;
    };

    StreamLifecycleReconciler(net::WifiConnectionManager* wifi,
                              source::screen::IScreenControlTransport* transport,
                              ScreenSessionRegistry* registry, MediaPipelineSupervisor* media,
                              AudioVideoSettingsController* settings,
                              MoonlightPlayCoordinator* moonlightPlay,
                              InputOwnershipCoordinator* input, QObject* parent = nullptr);
    ~StreamLifecycleReconciler() override = default;

    StreamLifecycleReconciler(const StreamLifecycleReconciler&) = delete;
    StreamLifecycleReconciler& operator=(const StreamLifecycleReconciler&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    void clearCallbacks() noexcept { callbacks_ = {}; }

    void reconcileStream(const QString& connectionId, const models::ScreenStateDto& state);
    void startStreamFromDto(const QString& connectionId, const models::ScreenStreamDto& stream);
    void releaseOtherActiveStream(const QString& incomingConnId);
    void handleAudioDeviceLost(const QString& connectionId, bool soundAlone);
    void handleFatalVideoDecoderFailure(const QString& connectionId);
    void handleStreamEndedOnWire(const QString& connectionId, std::uint8_t reasonWire);

  Q_SIGNALS:
    void stateChanged();
    void adminStoppedStream(const QString& connectionId, const QString& pcName);

  private:
    dish::screen::ScreenSnapshot snapshotFor(const QString& connectionId) const;
    void reconcileStartOrKeep(const QString& connectionId, const models::ScreenStateDto& state,
                              const dish::screen::ScreenSnapshot& snap, bool activeForThisPc,
                              std::uint32_t currentId);
    void stopSatelliteLocally();

    net::WifiConnectionManager* wifi_ = nullptr;
    source::screen::IScreenControlTransport* transport_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
    MediaPipelineSupervisor* media_ = nullptr;
    AudioVideoSettingsController* settings_ = nullptr;
    MoonlightPlayCoordinator* moonlightPlay_ = nullptr;
    InputOwnershipCoordinator* input_ = nullptr;
    Callbacks callbacks_;
};

} // namespace dish::composer
