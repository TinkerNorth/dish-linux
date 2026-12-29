// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns Moonlight Play session orchestration, active host/app tracking, live
// reconfigure forwarding, and paired Moonlight PC projections so
// MultiStreamController stays independent of MoonlightManager internals.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "composer/MultiStreamTypes.h"
#include "composer/PlayStateProjector.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <QObject>
#include <QSet>
#include <QString>

#include <vector>

namespace dish::source {
class PriorityRequester;
namespace moon {
class MoonlightManager;
}
} // namespace dish::source

namespace dish::composer {

class PowerLifecycleBridge;

class MoonlightPlayCoordinator : public QObject {
    Q_OBJECT

  public:
    MoonlightPlayCoordinator(source::moon::MoonlightManager* moonlight,
                             source::PriorityRequester* priority,
                             source::screen::VideoFrameExchange* frameExchange,
                             const source::screen::VideoCapabilities* videoCaps,
                             QObject* parent = nullptr);
    ~MoonlightPlayCoordinator() override = default;

    MoonlightPlayCoordinator(const MoonlightPlayCoordinator&) = delete;
    MoonlightPlayCoordinator& operator=(const MoonlightPlayCoordinator&) = delete;

    bool isPlayOpen() const noexcept;
    bool knowsHost(const QString& connectionId) const;
    QString hostDisplayName(const QString& connectionId) const;
    QString activeHostUuid() const { return activeHostUuid_; }
    QString activeAppId() const { return activeAppId_; }
    QString activeAppName() const { return activeAppName_; }

    bool startPlay(const QString& hostUuid, const QString& appId, const QString& appName,
                   const moonrtsp::StreamConfig& cfg);
    bool reconfigurePlay(const moonrtsp::StreamConfig& cfg);
    void stopPlay(bool clearExchange = true);
    void setAudioMuted(bool muted) noexcept;
    void quitHostApp(const QString& hostUuid);

    MoonlightPlayProjectionInput projectionInput() const;
    std::vector<PcRecordView> pairedPcViews(const QSet<QString>& excludeIps,
                                            const PowerLifecycleBridge* power) const;

  Q_SIGNALS:
    void stateChanged();
    void appsChangedForHost(const QString& hostUuid);
    void reconfigureFinished(bool ok);

  private:
    source::moon::MoonlightManager* moonlight_ = nullptr;
    source::PriorityRequester* priority_ = nullptr;
    source::screen::VideoFrameExchange* frameExchange_ = nullptr;
    const source::screen::VideoCapabilities* videoCaps_ = nullptr;

    QString activeHostUuid_;
    QString activeAppId_;
    QString activeAppName_;
};

} // namespace dish::composer
