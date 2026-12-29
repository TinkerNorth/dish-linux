// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the active Protocol 6/7/8 screen/sound OS media pipeline:
//   - UDP media socket, ScreenMediaReceiver, ScreenVideoDecoder, ScreenAudioOutput
//   - Wait-free VideoFrameExchange + eventfd frame wakeup + remote cursor mailbox
//   - Lock-free 14-field ScreenTelemetryMailbox + 2 Hz stats/loss sampling
//   - 10-minute still-picture display-wake hold (never true for sound alone)
//   - Sound-alone MPRIS2 state & tray status observable
// Strictly pure composer layer: ZERO tr(), ZERO QVariantMap, ZERO QML imports.

#pragma once

#include "Models/ScreenModels.h"
#include "architecture/Observable.h"
#include "composer/SoundAloneMediaBridge.h"
#include "composer/StreamTelemetryCollector.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaReceiver.h"
#include "source/screen/ScreenMpris.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source {
class PriorityRequester;
} // namespace dish::source

namespace dish::composer {

class MediaPipelineSupervisor : public QObject {
    Q_OBJECT

  public:
    struct ActiveStream {
        QString connectionId;
        std::uint32_t streamId = 0U;
        bool hasVideo = false;
        bool hasAudio = false;
        bool releaseSent = false;
        std::uint32_t maxFrameBytes = 0U;
        QString videoCodec;
        QString videoChroma;
        QString captureStrategy;
        int videoWidth = 0;
        int videoHeight = 0;
        int videoFps = 0;
        bool videoHdr10 = false;
        int audioChannels = 0;
        std::uint64_t startedUs = 0ULL;
        std::uint64_t lastStallFetchUs = 0ULL;
        int decoderWakeFd = -1;
        int audioWakeFd = -1;
        struct DecoderCallbackContext {
            int receiverWakeFd = -1;
            MediaPipelineSupervisor* supervisor = nullptr;
        };
        std::unique_ptr<DecoderCallbackContext> decoderCbCtx;
        std::unique_ptr<dish::screen::StreamClock> clock;
        std::unique_ptr<dish::screen::DecoderLink> decoderLink;
        std::unique_ptr<dish::screen::SoundLink> soundLink;
        std::unique_ptr<dish::screen::ViewerCounters> counters;
        std::unique_ptr<source::screen::ScreenMediaReceiver> receiver;
        std::unique_ptr<source::screen::ScreenVideoDecoder> decoder;
        std::unique_ptr<source::screen::ScreenAudioOutput> audio;

        ~ActiveStream();
    };

    struct Callbacks {
        std::function<QString(const QString& connectionId)> pcDisplayName;
        std::function<bool()> isAnyPlaySurfaceOpen;
        std::function<void()> raiseWindow;
    };

    MediaPipelineSupervisor(net::WifiConnectionManager* wifi, source::PriorityRequester* priority,
                            Callbacks callbacks = {}, QObject* parent = nullptr);
    ~MediaPipelineSupervisor() override;

    MediaPipelineSupervisor(const MediaPipelineSupervisor&) = delete;
    MediaPipelineSupervisor& operator=(const MediaPipelineSupervisor&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    // Detaches parent-owned callbacks during owner teardown so destructor paths
    // can never invoke callbacks into partially-destroyed sibling members.
    void clearCallbacks() noexcept { callbacks_ = {}; }

    source::screen::VideoFrameExchange* frameExchange() noexcept { return &frameExchange_; }
    const source::screen::VideoFrameExchange* frameExchange() const noexcept {
        return &frameExchange_;
    }
    const dish::screen::ScreenTelemetryMailbox& telemetryMailbox() const noexcept {
        return telemetry_.mailbox();
    }
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const {
        return telemetry_.snapshot();
    }
    bool hasLossSample() const noexcept { return telemetry_.hasLossSample(); }
    double rollingLossPercent() const noexcept { return telemetry_.rollingLossPercent(); }
    const arch::Observable<bool>& screenPictureAwake() const noexcept {
        return soundBridge_.screenPictureAwake();
    }
    const arch::Observable<std::string>& soundAlonePcName() const noexcept {
        return soundBridge_.soundAlonePcName();
    }
    const source::screen::VideoCapabilities& videoCapabilities() const noexcept {
        return videoCaps_;
    }
    const dish::screen::ViewerIdentity& viewerIdentity() const noexcept { return identity_; }

    void setFrameWakeCallback(std::function<void()> cb) { frameWakeCallback_ = std::move(cb); }
    int ensureMediaSocketPort();

    ActiveStream* activeStream() noexcept { return activeStream_.get(); }
    const ActiveStream* activeStream() const noexcept { return activeStream_.get(); }
    bool hasActiveVideo() const noexcept {
        return activeStream_ != nullptr && activeStream_->hasVideo;
    }
    bool hasActiveAudio() const noexcept {
        return activeStream_ != nullptr && activeStream_->hasAudio;
    }

    QString pausedSoundConnectionId() const { return soundBridge_.pausedSoundConnectionId(); }
    void setPausedSoundConnectionId(const QString& connId) {
        soundBridge_.setPausedSoundConnectionId(connId);
    }
    void clearPausedSoundConnectionId() { soundBridge_.clearPausedSoundConnectionId(); }

    bool hadFirstFrame() const noexcept { return hadFirstFrame_; }
    bool viewerStalled() const noexcept { return viewerStalled_; }
    bool cannotCapture() const noexcept { return cannotCapture_; }
    bool userLocalSoundMuted() const noexcept { return userLocalSoundMuted_; }
    void setUserLocalSoundMuted(bool muted) noexcept;
    void setPlaySurfaceVisible(bool visible);
    void setHeadlessAudioForTest(bool headless) noexcept { headlessAudioForTest_ = headless; }

    source::screen::MprisSoundState mprisState() const noexcept {
        return soundBridge_.mprisState();
    }
    void setMprisState(source::screen::MprisSoundState st) { soundBridge_.setMprisState(st); }
    void pauseMprisForTest() { soundBridge_.triggerPause(); }

    // Stream lifecycle operations (returns false if decoder/keys/audio failed to open).
    enum class StartFailureKind : std::uint8_t {
        None = 0,
        CryptoOrPeerInvalid,
        VideoDecoderFailed,
        AudioOutputFailed,
        ReceiverFailed,
    };

    StartFailureKind startStream(const QString& connectionId, const models::ScreenStreamDto& stream,
                                 int initialAudioChannelsHint = 0);
    bool reconcileActiveStreamMedia(const QString& connectionId,
                                    const models::ScreenStateDto& state,
                                    bool& outVideoDecoderFailed, bool& outAudioFailed);
    void setLiveAudioChannels(std::uint8_t channels) noexcept;
    void stopVideoDecoderOnly();
    void stopActiveStream(bool clearExchange = true);
    void migrateConnectionId(const QString& oldId, const QString& newId);

    void updateActiveStreamMetadata(const QString& connectionId,
                                    const models::ScreenStateDto& state);
    void publishTelemetrySnapshot() noexcept;
    void syncRemoteCursorMailbox();
    void updateMprisState();
    void updateSoundAloneTrayState();
    void updatePictureWakeHold();

    // Called periodically by MultiStreamController housekeeping & stats ticks.
    void tickHealthCheck();
    void tickStats();

  Q_SIGNALS:
    void firstFrameReceived();
    void statsChanged();
    void healthStateChanged();
    void streamEndedOnWire(const QString& connectionId, std::uint8_t reasonWire);
    void streamStallFetchNeeded(const QString& connectionId);
    void audioDeviceLost(const QString& connectionId, bool soundAlone);
    void fatalVideoDecoderFailure(const QString& connectionId);
    void mprisPlayRequested(const QString& connectionId);
    void mprisPauseRequested(const QString& connectionId);

  private:
    SoundAloneMediaBridge::ActiveMediaInfo activeMediaInfo() const;
    bool startVideoDecoderOn(ActiveStream& active, const models::StreamVideoDto& video);
    void stopVideoDecoderOn(ActiveStream& active);
    bool startAudioOutputOn(ActiveStream& active, std::size_t audioChannels);
    void stopAudioOutputOn(ActiveStream& active);
    void onFrameEventReadable();

  private Q_SLOTS:
    void onFatalVideoDecoderFailure();
    void onAudioDeviceLostCallback();

  private:
    net::WifiConnectionManager* wifi_ = nullptr;
    source::PriorityRequester* priority_ = nullptr;
    Callbacks callbacks_;

    dish::screen::ViewerIdentity identity_;
    source::screen::VideoCapabilities videoCaps_;
    int mediaSockFd_ = -1;
    source::screen::VideoFrameExchange frameExchange_;
    StreamTelemetryCollector telemetry_;
    int frameNotifyFd_ = -1;
    std::unique_ptr<QSocketNotifier> frameNotifier_;
    std::function<void()> frameWakeCallback_;
    SoundAloneMediaBridge soundBridge_;

    std::unique_ptr<ActiveStream> activeStream_;

    bool userLocalSoundMuted_ = false;
    bool headlessAudioForTest_ = false;
    bool hadFirstFrame_ = false;
    bool viewerStalled_ = false;
    bool cannotCapture_ = false;
    bool endFetchDispatched_ = false;
    std::uint32_t lastSyncedCursorVer_ = 0U;
    QTimer statsTimer_;
};

} // namespace dish::composer
