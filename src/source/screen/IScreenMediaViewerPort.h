// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only cold-lifecycle media viewer, system media controls (MPRIS2),
// and display-wake ports so dish_composer coordinators are deterministically
// testable with zero OS audio/video/D-Bus hardware.

#pragma once

#include "Models/ScreenModels.h"
#include "core/screen/ScreenTelemetry.h"

#include <QString>

#include <cstdint>
#include <functional>

namespace dish::source::screen {

enum class SystemMediaPlaybackState : std::uint8_t {
    Inactive = 0,
    Playing = 1,
    Paused = 2,
};

class ISystemMediaControlsPort {
  public:
    virtual ~ISystemMediaControlsPort() = default;

    virtual void setState(SystemMediaPlaybackState state, const QString& title,
                          const QString& artist) = 0;
    virtual SystemMediaPlaybackState state() const noexcept = 0;
    virtual void setHandlers(std::function<void()> onPlay, std::function<void()> onPause,
                             std::function<void()> onRaise) = 0;
};

class IDisplayWakePort {
  public:
    virtual ~IDisplayWakePort() = default;

    virtual void setDisplayAwake(bool awake) = 0;
};

struct ViewerStatusSnapshot {
    bool active = false;
    bool hasVideo = false;
    bool hasAudio = false;
    bool hadFirstFrame = false;
    bool stalled = false;
    bool cannotCapture = false;
    dish::screen::ScreenTelemetrySnapshot telemetry{};
};

class IScreenMediaViewerPort {
  public:
    virtual ~IScreenMediaViewerPort() = default;

    virtual bool openOrUpdate(const QString& connectionId, const models::ScreenStreamDto& stream,
                              int initialAudioChannelsHint) = 0;
    virtual void setLocalMuted(bool muted) noexcept = 0;
    virtual void stop(bool clearExchange = true) = 0;
    [[nodiscard]] virtual bool isActive() const noexcept = 0;
    [[nodiscard]] virtual ViewerStatusSnapshot readSnapshot() const noexcept = 0;
};

} // namespace dish::source::screen
