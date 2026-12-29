// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns sound-alone MPRIS2 state, tray pc-name observable, and the 10-minute
// still-picture display-wake hold (never true for sound alone).
// Extracted from MediaPipelineSupervisor for single-responsibility and fast
// deterministic testing over IClock + ISystemMediaControlsPort.

#pragma once

#include "architecture/Observable.h"
#include "core/ports/IClock.h"
#include "source/screen/IScreenMediaViewerPort.h"
#include "source/screen/ScreenMpris.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <string>

namespace dish::composer {

class SoundAloneMediaBridge : public QObject {
    Q_OBJECT

  public:
    struct ActiveMediaInfo {
        bool active = false;
        bool hasVideo = false;
        bool hasAudio = false;
        QString connectionId;
        QString displayName;
        bool anyPlaySurfaceOpen = false;
    };

    SoundAloneMediaBridge(const ports::IClock* clock = nullptr,
                          source::screen::ISystemMediaControlsPort* mediaControls = nullptr,
                          QObject* parent = nullptr);
    ~SoundAloneMediaBridge() override = default;

    SoundAloneMediaBridge(const SoundAloneMediaBridge&) = delete;
    SoundAloneMediaBridge& operator=(const SoundAloneMediaBridge&) = delete;

    void setRaiseWindowHandler(std::function<void()> onRaise) { onRaise_ = std::move(onRaise); }

    const arch::Observable<bool>& screenPictureAwake() const noexcept {
        return screenPictureAwake_;
    }
    const arch::Observable<std::string>& soundAlonePcName() const noexcept {
        return soundAlonePcName_;
    }

    QString pausedSoundConnectionId() const { return pausedSoundConnectionId_; }
    void setPausedSoundConnectionId(const QString& connId) { pausedSoundConnectionId_ = connId; }
    void clearPausedSoundConnectionId() { pausedSoundConnectionId_.clear(); }
    void migrateConnectionId(const QString& oldId, const QString& newId);

    source::screen::MprisSoundState mprisState() const noexcept;
    void setMprisState(source::screen::MprisSoundState state);
    void triggerPause();
    void triggerPlay();

    void setPlaySurfaceVisible(bool visible, const ActiveMediaInfo& info);
    void noteFrameArrived(const ActiveMediaInfo& info);
    void syncState(const ActiveMediaInfo& info);
    void updatePictureWakeHold(const ActiveMediaInfo& info);
    void updateMprisState(const ActiveMediaInfo& info);
    void updateSoundAloneTrayState(const ActiveMediaInfo& info);

  Q_SIGNALS:
    void playRequested(const QString& connectionId);
    void pauseRequested(const QString& connectionId);

  private:
    std::int64_t nowMs() const noexcept;
    void applyControlsState(source::screen::MprisSoundState state);

    ports::SteadyClock defaultClock_;
    const ports::IClock* clock_ = nullptr;
    source::screen::ISystemMediaControlsPort* mediaControls_ = nullptr;
    source::screen::ScreenMpris mpris_;
    std::function<void()> onRaise_;

    QString lastActiveConnId_;
    QString lastActiveTitle_;
    bool lastActiveSoundAlone_ = false;
    QString pausedSoundConnectionId_;
    bool playSurfaceVisible_ = false;
    std::int64_t lastFrameMs_ = 0;
    bool lastPictureAwake_ = false;
    arch::Observable<bool> screenPictureAwake_{false};
    arch::Observable<std::string> soundAlonePcName_{std::string{}};
};

} // namespace dish::composer
