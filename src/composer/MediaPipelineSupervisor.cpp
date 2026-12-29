// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MediaPipelineSupervisor.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/util/Hex.h"
#include "core/model/Protocol.h"
#include "core/reducer/KeepAwake.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/system/ThreadPriority.h"

#include <QMetaObject>

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace dish::composer {

namespace {

constexpr std::uint64_t kViewerStallThresholdUs = 1'000'000ULL;
constexpr std::uint64_t kStallFetchThresholdUs = 5'000'000ULL;
constexpr int kStatsIntervalMs = 500; // D-96: 2 Hz telemetry HUD cadence
constexpr std::uint32_t kDefaultMaxFrameBytes = 2U * 1024U * 1024U;

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

MediaPipelineSupervisor::ActiveStream::~ActiveStream() {
    // Stop decoder strictly BEFORE receiver so VideoDecode never wakes a
    // destroyed receiver, then stop receiver and audio before closing the
    // shared non-owning eventfds.
    if (decoder != nullptr) { decoder->stop(); }
    if (receiver != nullptr) { receiver->stop(); }
    if (audio != nullptr) { audio->stop(); }
    audio.reset();
    decoder.reset();
    receiver.reset();
    decoderCbCtx.reset();
    if (decoderWakeFd >= 0) {
        ::close(decoderWakeFd);
        decoderWakeFd = -1;
    }
    if (audioWakeFd >= 0) {
        ::close(audioWakeFd);
        audioWakeFd = -1;
    }
}

MediaPipelineSupervisor::MediaPipelineSupervisor(net::WifiConnectionManager* wifi,
                                                 source::PriorityRequester* priority,
                                                 Callbacks callbacks, QObject* parent)
    : QObject(parent), wifi_(wifi), priority_(priority), callbacks_(std::move(callbacks)),
      videoCaps_(source::screen::probeVideoCapabilities()),
      mediaSockFd_(source::screen::openMediaSocket()), frameNotifyFd_(source::screen::openWakeFd()),
      mpris_(source::screen::ScreenMpris::Callbacks{
                 [this] {
                     const QString target =
                         !pausedSoundConnectionId_.isEmpty()
                             ? pausedSoundConnectionId_
                             : (activeStream_ != nullptr ? activeStream_->connectionId : QString());
                     if (!target.isEmpty()) { Q_EMIT mprisPlayRequested(target); }
                 },
                 [this] {
                     if (activeStream_ != nullptr && !activeStream_->hasVideo &&
                         activeStream_->hasAudio) {
                         const QString connId = activeStream_->connectionId;
                         pausedSoundConnectionId_ = connId;
                         mpris_.setState(source::screen::MprisSoundState::Paused);
                         Q_EMIT mprisPauseRequested(connId);
                     }
                 },
                 [this] {
                     if (callbacks_.raiseWindow) { callbacks_.raiseWindow(); }
                 },
             },
             this) {
    if (frameNotifyFd_ >= 0) {
        frameExchange_.setNotifyEventFd(frameNotifyFd_);
        frameNotifier_ =
            std::make_unique<QSocketNotifier>(frameNotifyFd_, QSocketNotifier::Read, this);
        QObject::connect(frameNotifier_.get(), &QSocketNotifier::activated, this,
                         &MediaPipelineSupervisor::onFrameEventReadable);
    }

    statsTimer_.setInterval(kStatsIntervalMs);
    QObject::connect(&statsTimer_, &QTimer::timeout, this, &MediaPipelineSupervisor::tickStats);
    statsTimer_.start();
}

MediaPipelineSupervisor::~MediaPipelineSupervisor() {
    statsTimer_.stop();
    callbacks_ = {};
    stopActiveStream(true);
    frameExchange_.setNotifyEventFd(-1);
    frameNotifier_.reset();
    if (frameNotifyFd_ >= 0) {
        ::close(frameNotifyFd_);
        frameNotifyFd_ = -1;
    }
    if (mediaSockFd_ >= 0) {
        ::close(mediaSockFd_);
        mediaSockFd_ = -1;
    }
}

int MediaPipelineSupervisor::ensureMediaSocketPort() {
    if (mediaSockFd_ < 0) { mediaSockFd_ = source::screen::openMediaSocket(); }
    const std::uint16_t boundPort = source::screen::mediaSocketPort(mediaSockFd_);
    return boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
}

void MediaPipelineSupervisor::setUserLocalSoundMuted(bool muted) noexcept {
    userLocalSoundMuted_ = muted;
    if (activeStream_ != nullptr && activeStream_->audio != nullptr) {
        activeStream_->audio->setLocalMuted(muted);
    }
}

void MediaPipelineSupervisor::setPlaySurfaceVisible(bool visible) {
    if (playSurfaceVisible_ == visible) { return; }
    playSurfaceVisible_ = visible;
    if (visible && callbacks_.isAnyPlaySurfaceOpen && callbacks_.isAnyPlaySurfaceOpen()) {
        lastFrameMs_ = steadyNowMs();
    }
    updatePictureWakeHold();
}

void MediaPipelineSupervisor::setLiveAudioChannels(std::uint8_t channels) noexcept {
    if (activeStream_ == nullptr) { return; }
    const std::uint8_t ch = (channels == 6U || channels == 8U) ? channels : 2U;
    activeStream_->audioChannels = static_cast<int>(ch);
    if (activeStream_->receiver != nullptr) { activeStream_->receiver->setAudioChannels(ch); }
}

bool MediaPipelineSupervisor::startVideoDecoderOn(ActiveStream& active,
                                                  const models::StreamVideoDto& video) {
    const auto codecId = source::screen::videoCodecFromWireName(video.codec.toStdString());
    const source::screen::ProbedVideoCodec* probed =
        codecId.has_value() ? videoCaps_.find(*codecId) : nullptr;
    if (!codecId.has_value() || probed == nullptr || probed->backends.empty()) { return false; }

    source::screen::ScreenVideoDecoder::Callbacks decCbs;
    decCbs.context = active.decoderCbCtx.get();
    decCbs.requestRecoveryWake = [](void* ctx) {
        const auto* cbCtx = static_cast<const ActiveStream::DecoderCallbackContext*>(ctx);
        if (cbCtx != nullptr) { source::screen::signalWakeFd(cbCtx->receiverWakeFd); }
    };
    decCbs.onFatalDecoderFailure = [](void* ctx) {
        const auto* cbCtx = static_cast<const ActiveStream::DecoderCallbackContext*>(ctx);
        if (cbCtx == nullptr || cbCtx->supervisor == nullptr) { return; }
        MediaPipelineSupervisor* sup = cbCtx->supervisor;
        QMetaObject::invokeMethod(
            sup,
            [sup] {
                if (sup->activeStream_ != nullptr && sup->activeStream_->hasVideo) {
                    Q_EMIT sup->fatalVideoDecoderFailure(sup->activeStream_->connectionId);
                }
            },
            Qt::QueuedConnection);
    };

    active.decoder = std::make_unique<source::screen::ScreenVideoDecoder>(
        *codecId, probed->backends, video.fps > 0 ? static_cast<std::uint32_t>(video.fps) : 60U,
        *active.decoderLink, *active.clock, frameExchange_, decCbs, active.decoderWakeFd,
        video.isHdr10(), active.maxFrameBytes, priority_);
    if (!active.decoder->start()) {
        active.decoder.reset();
        return false;
    }
    active.videoCodec = video.codec;
    active.videoChroma = video.chroma;
    active.videoWidth = video.width;
    active.videoHeight = video.height;
    active.videoFps = video.fps;
    active.videoHdr10 = video.isHdr10();
    active.hasVideo = true;
    return true;
}

void MediaPipelineSupervisor::stopVideoDecoderOn(ActiveStream& active) {
    if (active.decoder != nullptr) {
        active.decoder->stop();
        active.decoder.reset();
    }
    if (active.decoderLink != nullptr) {
        dish::screen::ReadyFrame stale;
        while (active.decoderLink->ready.pop(&stale, 1U) == 1U) {
            const std::uint8_t slot = stale.slot;
            active.decoderLink->givenBack.push(&slot, 1U);
        }
        active.decoderLink->behind.store(false, std::memory_order_release);
        active.decoderLink->decode10us.store(0U, std::memory_order_release);
    }
    if (active.receiver != nullptr) { active.receiver->wake(); }
    active.hasVideo = false;
    active.videoCodec.clear();
    active.videoChroma.clear();
    active.videoWidth = 0;
    active.videoHeight = 0;
    active.videoFps = 0;
    active.videoHdr10 = false;
    hadFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    frameExchange_.clear();
}

void MediaPipelineSupervisor::stopVideoDecoderOnly() {
    if (activeStream_ != nullptr) {
        stopVideoDecoderOn(*activeStream_);
        updateMprisState();
        updateSoundAloneTrayState();
        updatePictureWakeHold();
    }
}

bool MediaPipelineSupervisor::startAudioOutputOn(ActiveStream& active, std::size_t audioChannels) {
    if (active.soundLink != nullptr) {
        dish::screen::SoundPacket stale;
        while (active.soundLink->packets.pop(&stale, 1U) == 1U) {}
    }
    const std::size_t clampedCh = dish::screen::clampSoundChannels(audioChannels);
    active.audio = std::make_unique<source::screen::ScreenAudioOutput>(
        *active.soundLink,
        [this] {
            QMetaObject::invokeMethod(
                this,
                [this] {
                    if (activeStream_ != nullptr && activeStream_->hasAudio) {
                        const QString connId = activeStream_->connectionId;
                        const bool soundAlone = !activeStream_->hasVideo;
                        if (soundAlone) {
                            pausedSoundConnectionId_ = connId;
                            mpris_.setState(source::screen::MprisSoundState::Paused);
                        }
                        Q_EMIT audioDeviceLost(connId, soundAlone);
                    }
                },
                Qt::QueuedConnection);
        },
        priority_, active.audioWakeFd, clampedCh,
        source::screen::ScreenAudioOutput::EndpointLossPolicy::RecoverOrStop);
    active.audio->setLocalMuted(userLocalSoundMuted_);
    if (!active.audio->start(headlessAudioForTest_)) {
        active.audio.reset();
        active.hasAudio = false;
        return false;
    }
    active.audioChannels = static_cast<int>(clampedCh);
    active.hasAudio = true;
    return true;
}

void MediaPipelineSupervisor::stopAudioOutputOn(ActiveStream& active) {
    if (active.audio != nullptr) {
        active.audio->stop();
        active.audio.reset();
    }
    active.audioChannels = 0;
    active.hasAudio = false;
}

MediaPipelineSupervisor::StartFailureKind
MediaPipelineSupervisor::startStream(const QString& connectionId,
                                     const models::ScreenStreamDto& stream,
                                     int initialAudioChannelsHint) {
    stopActiveStream(true);

    if (wifi_ == nullptr) { return StartFailureKind::CryptoOrPeerInvalid; }
    auto* conn = wifi_->get(connectionId);
    if (conn == nullptr) { return StartFailureKind::CryptoOrPeerInvalid; }

    const auto pairingBytes = wifi_->sessionPairingKey(connectionId);
    const auto saltBytes = dish::util::fromHex(stream.salt.toStdString());
    const auto tagBytes = dish::util::fromHex(stream.viewerTag.toStdString());
    const std::string aeadStd = stream.aead.toStdString();
    const auto cipher = dish::screen::mediaCipherFromName(aeadStd.c_str());
    const auto peer = source::screen::makeIpv4Peer(conn->server().ip.toStdString(),
                                                   static_cast<std::uint16_t>(stream.port));
    if (!pairingBytes.has_value() || !saltBytes.has_value() ||
        saltBytes->size() != dish::screen::kStreamSaltBytes || !tagBytes.has_value() ||
        tagBytes->size() != dish::screen::kViewerTagBytes || !cipher.has_value() ||
        !peer.has_value()) {
        return StartFailureKind::CryptoOrPeerInvalid;
    }

    dish::screen::StreamSalt streamSalt{};
    std::copy(saltBytes->begin(), saltBytes->end(), streamSalt.begin());
    dish::screen::ViewerTag expectedTag{};
    std::copy(tagBytes->begin(), tagBytes->end(), expectedTag.begin());
    dish::screen::StreamKeys keys;
    if (!identity_.deriveOnce(*pairingBytes, streamSalt, expectedTag, stream.id, keys)) {
        return StartFailureKind::CryptoOrPeerInvalid;
    }

    auto active = std::make_unique<ActiveStream>();
    active->connectionId = connectionId;
    active->streamId = stream.id;
    active->captureStrategy = stream.captureStrategy;
    active->hasVideo = stream.video.has_value();
    active->hasAudio = stream.audio.has_value();
    if (mediaSockFd_ < 0) { mediaSockFd_ = source::screen::openMediaSocket(); }
    if (mediaSockFd_ < 0) { return StartFailureKind::ReceiverFailed; }

    active->decoderWakeFd = source::screen::openWakeFd();
    active->audioWakeFd = source::screen::openWakeFd();
    if (active->decoderWakeFd < 0 || active->audioWakeFd < 0) {
        return StartFailureKind::ReceiverFailed;
    }

    active->clock = std::make_unique<dish::screen::StreamClock>();
    active->decoderLink = std::make_unique<dish::screen::DecoderLink>();
    active->soundLink = std::make_unique<dish::screen::SoundLink>();
    active->counters = std::make_unique<dish::screen::ViewerCounters>();

    const int streamCh =
        stream.audio.has_value() && (stream.audio->channels == 2 || stream.audio->channels == 6 ||
                                     stream.audio->channels == 8)
            ? stream.audio->channels
            : ((initialAudioChannelsHint == 6 || initialAudioChannelsHint == 8)
                   ? initialAudioChannelsHint
                   : 2);

    dish::screen::StreamOffer offer;
    offer.streamId = stream.id;
    offer.cipher = *cipher;
    offer.maxFrameBytes =
        stream.video.has_value()
            ? (stream.maxFrameBytes > 0 ? static_cast<std::uint32_t>(stream.maxFrameBytes)
                                        : kDefaultMaxFrameBytes)
            : 0U;
    offer.reportEveryFrames =
        stream.reportEveryFrames > 0 ? static_cast<std::uint32_t>(stream.reportEveryFrames) : 1U;
    offer.frameIntervalUs = (stream.video.has_value() && stream.video->fps > 0)
                                ? static_cast<std::uint32_t>(1'000'000 / stream.video->fps)
                                : 16'667U;
    offer.hdr10 = stream.video.has_value() && stream.video->isHdr10();
    offer.audioChannels = static_cast<std::uint8_t>(streamCh);
    active->maxFrameBytes = offer.maxFrameBytes;

    source::screen::ScreenMediaReceiver::Wakes wakes;
    wakes.context = active.get();
    wakes.frameReady = [](void* ctx) {
        const auto* st = static_cast<const ActiveStream*>(ctx);
        if (st != nullptr) { source::screen::signalWakeFd(st->decoderWakeFd); }
    };
    wakes.soundReady = [](void* ctx) {
        const auto* st = static_cast<const ActiveStream*>(ctx);
        if (st != nullptr) { source::screen::signalWakeFd(st->audioWakeFd); }
    };
    active->receiver = std::make_unique<source::screen::ScreenMediaReceiver>(
        mediaSockFd_, *peer, offer, keys, *active->clock, *active->decoderLink, *active->soundLink,
        *active->counters, wakes, priority_);
    active->decoderCbCtx = std::make_unique<ActiveStream::DecoderCallbackContext>(
        ActiveStream::DecoderCallbackContext{active->receiver->wakeFd(), this});

    if (stream.video.has_value()) {
        if (!startVideoDecoderOn(*active, *stream.video)) {
            return StartFailureKind::VideoDecoderFailed;
        }
    }

    if (stream.audio.has_value()) {
        if (!startAudioOutputOn(*active, static_cast<std::size_t>(streamCh)) &&
            !stream.video.has_value()) {
            return StartFailureKind::AudioOutputFailed;
        }
    }

    if (!active->receiver->start()) { return StartFailureKind::ReceiverFailed; }
    active->startedUs = active->clock->nowUs();

    activeStream_ = std::move(active);
    pausedSoundConnectionId_.clear();
    hadFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    userLocalSoundMuted_ = false;
    endFetchDispatched_ = false;
    if (activeStream_->hasVideo) { lastFrameMs_ = steadyNowMs(); }
    publishTelemetrySnapshot();
    updateMprisState();
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    return StartFailureKind::None;
}

bool MediaPipelineSupervisor::reconcileActiveStreamMedia(const QString& connectionId,
                                                         const models::ScreenStateDto& state,
                                                         bool& outVideoDecoderFailed,
                                                         bool& outAudioFailed) {
    outVideoDecoderFailed = false;
    outAudioFailed = false;
    if (activeStream_ == nullptr || activeStream_->connectionId != connectionId ||
        !state.stream.has_value()) {
        return false;
    }

    const models::ScreenStreamDto& stream = *state.stream;
    const bool wantVideo = state.video.on == QLatin1String("self") && stream.video.has_value();
    const bool wantAudio = state.audio.on == QLatin1String("self") && stream.audio.has_value();

    if (!wantVideo) {
        if (activeStream_->counters != nullptr) {
            activeStream_->counters->hdr10Active.store(false, std::memory_order_relaxed);
        }
        if (activeStream_->decoder != nullptr || activeStream_->hasVideo) {
            stopVideoDecoderOn(*activeStream_);
        }
    } else if (stream.video.has_value() && activeStream_->maxFrameBytes > 0U) {
        const models::StreamVideoDto& video = *stream.video;
        const bool wantHdr10 = video.isHdr10();
        const bool paramsChanged =
            activeStream_->decoder == nullptr || activeStream_->videoCodec != video.codec ||
            activeStream_->videoWidth != video.width ||
            activeStream_->videoHeight != video.height || activeStream_->videoFps != video.fps ||
            activeStream_->videoHdr10 != wantHdr10 || activeStream_->videoChroma != video.chroma;
        if (paramsChanged) {
            if (activeStream_->decoder != nullptr) { stopVideoDecoderOn(*activeStream_); }
            activeStream_->decoderLink->life.fetch_add(1U, std::memory_order_release);
            if (startVideoDecoderOn(*activeStream_, video)) {
                activeStream_->hasVideo = true;
                hadFirstFrame_ = false;
                lastFrameMs_ = steadyNowMs();
                if (activeStream_->receiver != nullptr) { activeStream_->receiver->wake(); }
            } else {
                outVideoDecoderFailed = true;
            }
        } else if (activeStream_->decoder != nullptr) {
            activeStream_->decoder->setStreamHdr10(wantHdr10);
        }
        if (activeStream_->counters != nullptr) {
            activeStream_->counters->hdr10Active.store(wantHdr10, std::memory_order_relaxed);
        }
    }

    if (!wantAudio) {
        if (activeStream_->audio != nullptr || activeStream_->hasAudio) {
            stopAudioOutputOn(*activeStream_);
        }
    } else {
        const int desiredChannels = (stream.audio.has_value() &&
                                     (stream.audio->channels == 2 || stream.audio->channels == 6 ||
                                      stream.audio->channels == 8))
                                        ? stream.audio->channels
                                        : static_cast<int>(dish::screen::kSoundChannels);
        if (activeStream_->audio == nullptr) {
            if (!startAudioOutputOn(*activeStream_, static_cast<std::size_t>(desiredChannels))) {
                outAudioFailed = true;
            }
        } else if (activeStream_->audioChannels != desiredChannels) {
            // Live in-band channel switch (ERR-WIRE-17/20): update LaneReceiver
            // fallback channel count so ScreenAudioOutput::decodeLoop reconfigures
            // its backend cleanly without tearing down the media socket or decoder.
            setLiveAudioChannels(static_cast<std::uint8_t>(desiredChannels));
        }
    }
    return true;
}

void MediaPipelineSupervisor::stopActiveStream(bool clearExchange) {
    activeStream_.reset();
    lastSyncedCursorVer_ = 0U;
    frameExchange_.cursorMailbox().clear();
    telemetryMailbox_.reset();
    hadFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    userLocalSoundMuted_ = false;
    endFetchDispatched_ = false;
    if (clearExchange) { frameExchange_.clear(); }
    updateSoundAloneTrayState();
    updatePictureWakeHold();
}

void MediaPipelineSupervisor::migrateConnectionId(const QString& oldId, const QString& newId) {
    if (activeStream_ != nullptr && activeStream_->connectionId == oldId) {
        activeStream_->connectionId = newId;
    }
    if (pausedSoundConnectionId_ == oldId) { pausedSoundConnectionId_ = newId; }
    updateSoundAloneTrayState();
}

void MediaPipelineSupervisor::syncRemoteCursorMailbox() {
    if (activeStream_ == nullptr || activeStream_->counters == nullptr) { return; }
    const auto& src = activeStream_->counters->cursorMailbox;
    const std::uint32_t ver = src.version();
    if (ver == lastSyncedCursorVer_) { return; }
    dish::screen::CursorShapeSnapshot snap{};
    if (!src.read(snap)) { return; }
    lastSyncedCursorVer_ = ver;
    if (!snap.active) {
        frameExchange_.cursorMailbox().clear();
    } else if (snap.isCustomRgba && snap.rgbaBytes > 0U) {
        frameExchange_.cursorMailbox().publishCustomRgba(
            snap.visible, snap.x, snap.y, snap.shapeGen, snap.width, snap.height, snap.hotspotX,
            snap.hotspotY, snap.rgba.data(), snap.rgbaBytes);
    } else {
        frameExchange_.cursorMailbox().publishStandard(snap.visible, snap.x, snap.y, snap.shapeGen,
                                                       snap.standardShapeId);
    }
}

void MediaPipelineSupervisor::onFrameEventReadable() {
    source::screen::drainWakeFd(frameNotifyFd_);
    syncRemoteCursorMailbox();
    const bool hasFrames = frameExchange_.frameCount() > 0ULL;
    const bool firstFrame = !hadFirstFrame_ && hasFrames;
    if (firstFrame) { hadFirstFrame_ = true; }
    if (hasFrames) { lastFrameMs_ = steadyNowMs(); }
    updatePictureWakeHold();
    if (frameWakeCallback_) { frameWakeCallback_(); }
    if (firstFrame) { Q_EMIT firstFrameReceived(); }
}

void MediaPipelineSupervisor::tickStats() {
    if (activeStream_ != nullptr) {
        publishTelemetrySnapshot();
        syncRemoteCursorMailbox();
    }
    const bool anyPlayOpen =
        callbacks_.isAnyPlaySurfaceOpen ? callbacks_.isAnyPlaySurfaceOpen() : hasActiveVideo();
    if (!anyPlayOpen) { return; }
    if (activeStream_ != nullptr && activeStream_->counters != nullptr) {
        const std::uint64_t shown =
            activeStream_->counters->framesShown.load(std::memory_order_relaxed);
        const std::uint64_t lost =
            activeStream_->counters->framesLost.load(std::memory_order_relaxed);
        auto& hist = activeStream_->lossHistory;
        const std::size_t cap = hist.size();
        if (activeStream_->lossHistoryCount > 0U) {
            const std::size_t oldestIdx =
                (activeStream_->lossHistoryHead + cap - activeStream_->lossHistoryCount) % cap;
            const auto& oldest = hist[oldestIdx];
            const std::uint64_t dShown = shown >= oldest.shown ? (shown - oldest.shown) : 0ULL;
            const std::uint64_t dLost = lost >= oldest.lost ? (lost - oldest.lost) : 0ULL;
            const std::uint64_t total = dShown + dLost;
            if (total > 0ULL) {
                activeStream_->hasLossSample = true;
                activeStream_->rollingLossPercent =
                    (static_cast<double>(dLost) * 100.0) / static_cast<double>(total);
            }
        }
        hist[activeStream_->lossHistoryHead] = ActiveStream::LossSample{shown, lost};
        activeStream_->lossHistoryHead = (activeStream_->lossHistoryHead + 1U) % cap;
        if (activeStream_->lossHistoryCount < cap) { ++activeStream_->lossHistoryCount; }
    }
    Q_EMIT statsChanged();
}

void MediaPipelineSupervisor::tickHealthCheck() {
    bool changed = false;
    if (activeStream_ != nullptr && activeStream_->counters != nullptr) {
        if (activeStream_->counters->ended.load(std::memory_order_acquire) &&
            !endFetchDispatched_) {
            endFetchDispatched_ = true;
            const auto reasonWire = static_cast<std::uint8_t>(
                activeStream_->counters->endReason.load(std::memory_order_relaxed));
            Q_EMIT streamEndedOnWire(activeStream_->connectionId, reasonWire);
        }
        if (activeStream_ != nullptr && activeStream_->clock != nullptr) {
            const std::uint64_t heardUs =
                activeStream_->counters->heardUs.load(std::memory_order_relaxed);
            const std::uint64_t nowUs = activeStream_->clock->nowUs();
            const std::uint64_t silentSinceUs =
                (heardUs == dish::screen::kUnknownUs) ? activeStream_->startedUs : heardUs;
            const std::uint64_t silentUs = nowUs > silentSinceUs ? (nowUs - silentSinceUs) : 0ULL;

            if (silentUs >= kStallFetchThresholdUs &&
                (activeStream_->lastStallFetchUs == 0ULL ||
                 (nowUs > activeStream_->lastStallFetchUs &&
                  (nowUs - activeStream_->lastStallFetchUs) >= kStallFetchThresholdUs))) {
                activeStream_->lastStallFetchUs = nowUs;
                Q_EMIT streamStallFetchNeeded(activeStream_->connectionId);
            }

            if (activeStream_ != nullptr && activeStream_->hasVideo) {
                const bool stalledNow = silentUs >= kViewerStallThresholdUs;
                bool cannotCapNow =
                    activeStream_->counters->cannotCapture.load(std::memory_order_relaxed);
                if (!cannotCapNow && wifi_ != nullptr) {
                    if (const auto* conn = wifi_->get(activeStream_->connectionId)) {
                        const auto& caps = conn->lastCapabilities();
                        if (caps.has_value() && caps->hasHostScreen &&
                            caps->hostScreen.available == std::optional<bool>(false)) {
                            cannotCapNow = true;
                        }
                    }
                }
                if (stalledNow != viewerStalled_ || cannotCapNow != cannotCapture_) {
                    viewerStalled_ = stalledNow;
                    cannotCapture_ = cannotCapNow;
                    changed = true;
                }
            }
        }
        publishTelemetrySnapshot();
    }
    updatePictureWakeHold();
    if (changed) { Q_EMIT healthStateChanged(); }
}

void MediaPipelineSupervisor::updateMprisState() {
    if (activeStream_ != nullptr && activeStream_->hasVideo) {
        pausedSoundConnectionId_.clear();
        mpris_.setState(source::screen::MprisSoundState::Unregistered);
        return;
    }
    if (activeStream_ != nullptr && !activeStream_->hasVideo && activeStream_->hasAudio) {
        mpris_.setState(source::screen::MprisSoundState::Playing);
        return;
    }
    if (!pausedSoundConnectionId_.isEmpty()) {
        mpris_.setState(source::screen::MprisSoundState::Paused);
        return;
    }
    mpris_.setState(source::screen::MprisSoundState::Unregistered);
}

void MediaPipelineSupervisor::updateSoundAloneTrayState() {
    if (activeStream_ != nullptr && !activeStream_->hasVideo && activeStream_->hasAudio) {
        const QString pcName = callbacks_.pcDisplayName
                                   ? callbacks_.pcDisplayName(activeStream_->connectionId)
                                   : activeStream_->connectionId;
        soundAlonePcName_.set(pcName.toStdString());
        return;
    }
    soundAlonePcName_.set(std::string{});
}

void MediaPipelineSupervisor::updatePictureWakeHold() {
    const bool anyPlayOpen =
        callbacks_.isAnyPlaySurfaceOpen ? callbacks_.isAnyPlaySurfaceOpen() : hasActiveVideo();
    const bool awake = reducer::screenPictureAwakeAt(anyPlayOpen, playSurfaceVisible_, lastFrameMs_,
                                                     steadyNowMs());
    if (awake == lastPictureAwake_) { return; }
    lastPictureAwake_ = awake;
    screenPictureAwake_.set(awake);
}

void MediaPipelineSupervisor::updateActiveStreamMetadata(const QString& connectionId,
                                                         const models::ScreenStateDto& state) {
    if (activeStream_ == nullptr || activeStream_->connectionId != connectionId) { return; }
    StreamDescriptorMetadata meta{};
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(connectionId); conn != nullptr) {
            if (const auto& optCaps = conn->lastCapabilities(); optCaps.has_value()) {
                const auto& caps = *optCaps;
                const auto& scr = caps.hostScreenDetail;
                const auto& snd = caps.hostSoundDetail;
                meta.strategyActive =
                    dish::screen::parseHostDisplayStrategy(scr.strategyActive.toStdString());
                if (meta.strategyActive == dish::screen::HostDisplayStrategy::Unknown) {
                    meta.strategyActive = dish::screen::parseHostDisplayStrategy(
                        scr.strategyConfigured.toStdString());
                }
                meta.soundStrategyActive =
                    dish::screen::parseHostSoundStrategy(snd.strategyActive.toStdString());
                if (meta.soundStrategyActive == dish::screen::HostSoundStrategy::Unknown) {
                    meta.soundStrategyActive =
                        dish::screen::parseHostSoundStrategy(snd.strategyConfigured.toStdString());
                }
                meta.softwareEncoder = scr.softwareEncoder;
                meta.encoderBackend = scr.encoderName.toStdString();
                if (scr.hdrActive.has_value()) {
                    meta.hdr = *scr.hdrActive ? dish::screen::ScreenHdrProfile::Hdr10
                                              : dish::screen::ScreenHdrProfile::Sdr;
                }
            }
        }
    }
    if (state.stream.has_value()) {
        const auto& stream = *state.stream;
        if (stream.video.has_value()) {
            meta.codec = dish::screen::parseScreenCodec(stream.video->codec.toStdString());
            if (stream.video->width > 0) {
                meta.videoWidth = static_cast<std::uint32_t>(stream.video->width);
            }
            if (stream.video->height > 0) {
                meta.videoHeight = static_cast<std::uint32_t>(stream.video->height);
            }
            if (!stream.video->hdr.isEmpty()) {
                meta.hdr = dish::screen::parseScreenHdrProfile(stream.video->hdr.toStdString());
            } else if (stream.video->isHdr10()) {
                meta.hdr = dish::screen::ScreenHdrProfile::Hdr10;
            } else if (meta.hdr == dish::screen::ScreenHdrProfile::Unknown) {
                meta.hdr = dish::screen::ScreenHdrProfile::Sdr;
            }
            if (!stream.video->displayMode.isEmpty()) {
                meta.displayMode =
                    dish::screen::parseHostDisplayStrategy(stream.video->displayMode.toStdString());
            }
            if (stream.video->virtualRefreshHz > 0) {
                meta.virtualRefreshHz = static_cast<std::uint32_t>(stream.video->virtualRefreshHz);
            }
        }
        if (stream.audio.has_value() && !stream.audio->soundStrategy.isEmpty()) {
            const auto parsed =
                dish::screen::parseHostSoundStrategy(stream.audio->soundStrategy.toStdString());
            if (parsed != dish::screen::HostSoundStrategy::Unknown) {
                meta.soundStrategyActive = parsed;
            }
        }
        if (stream.telemetry.has_value()) {
            const auto& t = *stream.telemetry;
            if (!t.codec.isEmpty()) {
                const auto c = dish::screen::parseScreenCodec(t.codec.toStdString());
                if (c != dish::screen::ScreenCodec::Unknown) { meta.codec = c; }
            }
            if (!t.hdr.isEmpty()) {
                const auto h = dish::screen::parseScreenHdrProfile(t.hdr.toStdString());
                if (h != dish::screen::ScreenHdrProfile::Unknown) { meta.hdr = h; }
            }
            if (!t.displayMode.isEmpty()) {
                const auto dm = dish::screen::parseHostDisplayStrategy(t.displayMode.toStdString());
                if (dm != dish::screen::HostDisplayStrategy::Unknown) { meta.displayMode = dm; }
            }
            if (!t.strategyActive.isEmpty()) {
                const auto st =
                    dish::screen::parseHostDisplayStrategy(t.strategyActive.toStdString());
                if (st != dish::screen::HostDisplayStrategy::Unknown) { meta.strategyActive = st; }
            }
            if (!t.soundStrategyActive.isEmpty()) {
                const auto ss =
                    dish::screen::parseHostSoundStrategy(t.soundStrategyActive.toStdString());
                if (ss != dish::screen::HostSoundStrategy::Unknown) {
                    meta.soundStrategyActive = ss;
                }
            }
            if (!t.encoderName.isEmpty()) { meta.encoderBackend = t.encoderName.toStdString(); }
            if (t.hasSoftwareEncoder) { meta.softwareEncoder = t.softwareEncoder; }
        }
    }
    if (meta.displayMode == dish::screen::HostDisplayStrategy::Unknown) {
        meta.displayMode = meta.strategyActive;
    }
    if (meta.strategyActive == dish::screen::HostDisplayStrategy::Unknown) {
        meta.strategyActive = meta.displayMode;
    }
    activeStream_->metadata = std::move(meta);
}

void MediaPipelineSupervisor::publishTelemetrySnapshot() noexcept {
    if (activeStream_ == nullptr || activeStream_->counters == nullptr) {
        telemetryMailbox_.reset();
        return;
    }
    constexpr auto kRelaxed = std::memory_order_relaxed;
    const auto& c = *activeStream_->counters;
    const source::screen::PictureStats pStats = frameExchange_.stats();
    const StreamDescriptorMetadata& meta = activeStream_->metadata;

    dish::screen::ScreenTelemetryPod pod{};
    pod.captureUs = c.captureUs.load(kRelaxed);
    pod.encodeUs = c.encodeUs.load(kRelaxed);
    pod.hostQueueUs = c.hostQueueUs.load(kRelaxed);
    const std::uint64_t rttUs = c.roundTripUs.load(kRelaxed);
    pod.networkRttUs = rttUs == dish::screen::kUnknownUs
                           ? 0U
                           : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                 rttUs, std::numeric_limits<std::uint32_t>::max()));
    pod.clientDecodeUs = static_cast<std::uint32_t>(c.decode10us.load(kRelaxed)) * 10U;
    pod.clientPipelineUs = c.pipelineUs.load(kRelaxed);
    pod.renderUs = pod.clientPipelineUs > pod.clientDecodeUs
                       ? (pod.clientPipelineUs - pod.clientDecodeUs)
                       : 0U;
    const std::uint64_t shownFps = c.shownPerSecond.load(kRelaxed);
    pod.fps = shownFps > 0ULL ? static_cast<std::uint32_t>(shownFps) : ((pStats.fps10x + 5U) / 10U);
    pod.bitrateBps = c.bitsPerSecond.load(kRelaxed);
    pod.lossPerMillionRaw = c.lossPerMillion.load(kRelaxed);
    pod.jitterUs = c.jitterUs.load(kRelaxed);
    pod.framesDropped = c.framesDropped.load(kRelaxed);
    pod.codec = meta.codec;
    const bool wireHdr10 = c.hdr10Active.load(kRelaxed) || activeStream_->videoHdr10;
    pod.hdr = wireHdr10 ? dish::screen::ScreenHdrProfile::Hdr10 : meta.hdr;
    pod.hdrActive = (wireHdr10 || pod.hdr == dish::screen::ScreenHdrProfile::Hdr10) ? 1U : 0U;
    pod.displayMode = meta.displayMode;
    pod.strategyActive = meta.strategyActive;
    pod.soundStrategyActive = meta.soundStrategyActive;
    pod.virtualRefreshHz = meta.virtualRefreshHz;
    pod.videoWidth = pStats.width > 0U ? pStats.width : meta.videoWidth;
    pod.videoHeight = pStats.height > 0U ? pStats.height : meta.videoHeight;
    pod.softwareEncoder = meta.softwareEncoder ? 1U : 0U;
    pod.setEncoderName(meta.encoderBackend);

    telemetryMailbox_.publish(pod);
}

} // namespace dish::composer
