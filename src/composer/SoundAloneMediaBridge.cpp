// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SoundAloneMediaBridge.h"

#include "core/reducer/KeepAwake.h"

#include <utility>

namespace dish::composer {

namespace {

source::screen::SystemMediaPlaybackState toPortState(source::screen::MprisSoundState s) noexcept {
    switch (s) {
    case source::screen::MprisSoundState::Unregistered:
        return source::screen::SystemMediaPlaybackState::Inactive;
    case source::screen::MprisSoundState::Playing:
        return source::screen::SystemMediaPlaybackState::Playing;
    case source::screen::MprisSoundState::Paused:
        return source::screen::SystemMediaPlaybackState::Paused;
    }
    return source::screen::SystemMediaPlaybackState::Inactive;
}

source::screen::MprisSoundState fromPortState(source::screen::SystemMediaPlaybackState s) noexcept {
    switch (s) {
    case source::screen::SystemMediaPlaybackState::Inactive:
        return source::screen::MprisSoundState::Unregistered;
    case source::screen::SystemMediaPlaybackState::Playing:
        return source::screen::MprisSoundState::Playing;
    case source::screen::SystemMediaPlaybackState::Paused:
        return source::screen::MprisSoundState::Paused;
    }
    return source::screen::MprisSoundState::Unregistered;
}

} // namespace

SoundAloneMediaBridge::SoundAloneMediaBridge(
    const ports::IClock* clock, source::screen::ISystemMediaControlsPort* mediaControls,
    QObject* parent)
    : QObject(parent), clock_(clock != nullptr ? clock : &defaultClock_),
      mediaControls_(mediaControls), mpris_(source::screen::ScreenMpris::Callbacks{
                                                [this] { triggerPlay(); },
                                                [this] { triggerPause(); },
                                                [this] {
                                                    if (onRaise_) { onRaise_(); }
                                                },
                                            },
                                            nullptr) {
    if (mediaControls_ != nullptr) {
        mediaControls_->setHandlers([this] { triggerPlay(); }, [this] { triggerPause(); },
                                    [this] {
                                        if (onRaise_) { onRaise_(); }
                                    });
    }
}

SoundAloneMediaBridge::~SoundAloneMediaBridge() {
    if (mediaControls_ != nullptr) { mediaControls_->setHandlers({}, {}, {}); }
}

std::int64_t SoundAloneMediaBridge::nowMs() const noexcept { return clock_->nowMs(); }

void SoundAloneMediaBridge::applyControlsState(source::screen::MprisSoundState state) {
    if (mediaControls_ != nullptr) {
        const QString title =
            state == source::screen::MprisSoundState::Unregistered ? QString() : lastActiveTitle_;
        mediaControls_->setState(toPortState(state), title, QString());
    } else {
        mpris_.setState(state);
    }
}

source::screen::MprisSoundState SoundAloneMediaBridge::mprisState() const noexcept {
    return mediaControls_ != nullptr ? fromPortState(mediaControls_->state()) : mpris_.state();
}

void SoundAloneMediaBridge::setMprisState(source::screen::MprisSoundState state) {
    applyControlsState(state);
}

void SoundAloneMediaBridge::triggerPlay() {
    const QString target =
        !pausedSoundConnectionId_.isEmpty() ? pausedSoundConnectionId_ : lastActiveConnId_;
    if (!target.isEmpty()) { Q_EMIT playRequested(target); }
}

void SoundAloneMediaBridge::triggerPause() {
    if (lastActiveSoundAlone_ && !lastActiveConnId_.isEmpty()) {
        pausedSoundConnectionId_ = lastActiveConnId_;
        applyControlsState(source::screen::MprisSoundState::Paused);
        Q_EMIT pauseRequested(lastActiveConnId_);
    }
}

void SoundAloneMediaBridge::migrateConnectionId(const QString& oldId, const QString& newId) {
    if (lastActiveConnId_ == oldId) { lastActiveConnId_ = newId; }
    if (pausedSoundConnectionId_ == oldId) { pausedSoundConnectionId_ = newId; }
}

void SoundAloneMediaBridge::setPlaySurfaceVisible(bool visible, const ActiveMediaInfo& info) {
    if (playSurfaceVisible_ == visible) { return; }
    playSurfaceVisible_ = visible;
    if (visible && info.anyPlaySurfaceOpen) { lastFrameMs_ = nowMs(); }
    syncState(info);
}

void SoundAloneMediaBridge::noteFrameArrived(const ActiveMediaInfo& info) {
    lastFrameMs_ = nowMs();
    updatePictureWakeHold(info);
}

void SoundAloneMediaBridge::syncState(const ActiveMediaInfo& info) {
    lastActiveConnId_ = info.active ? info.connectionId : QString();
    lastActiveTitle_ = info.active
                           ? (info.displayName.isEmpty() ? info.connectionId : info.displayName)
                           : QString();
    lastActiveSoundAlone_ = info.active && !info.hasVideo && info.hasAudio;
    updateMprisState(info);
    updateSoundAloneTrayState(info);
    updatePictureWakeHold(info);
}

void SoundAloneMediaBridge::updateMprisState(const ActiveMediaInfo& info) {
    lastActiveConnId_ = info.active ? info.connectionId : QString();
    lastActiveTitle_ = info.active
                           ? (info.displayName.isEmpty() ? info.connectionId : info.displayName)
                           : QString();
    lastActiveSoundAlone_ = info.active && !info.hasVideo && info.hasAudio;
    if (info.active && info.hasVideo) {
        pausedSoundConnectionId_.clear();
        applyControlsState(source::screen::MprisSoundState::Unregistered);
        return;
    }
    if (lastActiveSoundAlone_) {
        applyControlsState(source::screen::MprisSoundState::Playing);
        return;
    }
    if (!pausedSoundConnectionId_.isEmpty()) {
        applyControlsState(source::screen::MprisSoundState::Paused);
        return;
    }
    applyControlsState(source::screen::MprisSoundState::Unregistered);
}

void SoundAloneMediaBridge::updateSoundAloneTrayState(const ActiveMediaInfo& info) {
    if (info.active && !info.hasVideo && info.hasAudio) {
        const QString name = info.displayName.isEmpty() ? info.connectionId : info.displayName;
        soundAlonePcName_.set(name.toStdString());
        return;
    }
    soundAlonePcName_.set(std::string{});
}

void SoundAloneMediaBridge::updatePictureWakeHold(const ActiveMediaInfo& info) {
    const bool awake = reducer::screenPictureAwakeAt(info.anyPlaySurfaceOpen, playSurfaceVisible_,
                                                     lastFrameMs_, nowMs());
    if (awake == lastPictureAwake_) { return; }
    lastPictureAwake_ = awake;
    screenPictureAwake_.set(awake);
}

} // namespace dish::composer
