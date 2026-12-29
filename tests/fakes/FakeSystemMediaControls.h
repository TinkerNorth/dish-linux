// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/screen/IScreenMediaViewerPort.h"

#include <utility>

namespace dish::test {

class FakeSystemMediaControls final : public source::screen::ISystemMediaControlsPort {
  public:
    void setState(source::screen::SystemMediaPlaybackState state, const QString& title,
                  const QString& artist) override {
        state_ = state;
        title_ = title;
        artist_ = artist;
        ++setStateCalls_;
    }

    source::screen::SystemMediaPlaybackState state() const noexcept override { return state_; }

    void setHandlers(std::function<void()> onPlay, std::function<void()> onPause,
                     std::function<void()> onRaise) override {
        onPlay_ = std::move(onPlay);
        onPause_ = std::move(onPause);
        onRaise_ = std::move(onRaise);
    }

    void triggerPlay() {
        if (onPlay_) { onPlay_(); }
    }
    void triggerPause() {
        if (onPause_) { onPause_(); }
    }
    void triggerRaise() {
        if (onRaise_) { onRaise_(); }
    }

    QString lastTitle() const { return title_; }
    QString lastArtist() const { return artist_; }
    int setStateCalls() const noexcept { return setStateCalls_; }

  private:
    source::screen::SystemMediaPlaybackState state_ =
        source::screen::SystemMediaPlaybackState::Inactive;
    QString title_;
    QString artist_;
    int setStateCalls_ = 0;
    std::function<void()> onPlay_;
    std::function<void()> onPause_;
    std::function<void()> onRaise_;
};

} // namespace dish::test
