// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MPRIS2 D-Bus media player service (org.mpris.MediaPlayer2 &
// org.mpris.MediaPlayer2.Player) registered EXCLUSIVELY while Dish holds a PC's
// sound alone ("Sound here", no picture showing locally).
//
// Per D-91 / D-94:
//   - Title is localized "PC sound" and artist "Dish" (NEVER the PC name!).
//   - CanSeek = false, CanGoNext = false, CanGoPrevious = false.
//   - Pause / Stop -> POST /api/screen {"audio":"none"} (stays registered Paused).
//   - Play -> POST /api/screen {"audio":"self"} (resumes live).
//   - Unregistered immediately when picture opens locally, sound stops on the PC,
//     or Sound here is turned off in Dish.

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <functional>

namespace dish::source::screen {

enum class MprisSoundState : std::uint8_t {
    Unregistered, // No sound-alone session active
    Playing,      // Actively playing PC sound alone
    Paused,       // Paused via MPRIS or headphone unplug (one Play click resumes live)
};

namespace detail {
class MprisPlayerAdaptor;
} // namespace detail

class ScreenMpris : public QObject {
    Q_OBJECT

  public:
    struct Callbacks {
        std::function<void()> onPlayRequested;
        std::function<void()> onPauseRequested;
        std::function<void()> onRaiseRequested;
    };

    explicit ScreenMpris(Callbacks callbacks = {}, QObject* parent = nullptr);
    ~ScreenMpris() override;

    ScreenMpris(const ScreenMpris&) = delete;
    ScreenMpris& operator=(const ScreenMpris&) = delete;

    void setState(MprisSoundState state);
    MprisSoundState state() const noexcept { return state_; }
    bool registeredOnBus() const noexcept { return registered_; }

    // Pure metadata builder exposed for unit testing (verifies "PC sound",
    // "Dish", and zero PC name leakage).
    static QVariantMap buildMetadata();
    static QString playbackStatusString(MprisSoundState state);

    // Invoked by D-Bus adaptors (and directly testable in unit tests).
    void handlePlay();
    void handlePause();
    void handlePlayPause();
    void handleStop();
    void handleRaise();

  private:
    void registerOnBus();
    void unregisterFromBus();
    void emitPlayerPropertiesChanged();

    Callbacks callbacks_;
    detail::MprisPlayerAdaptor* playerAdaptor_ = nullptr;
    MprisSoundState state_ = MprisSoundState::Unregistered;
    bool registered_ = false;
};

} // namespace dish::source::screen
