// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/StreamLifecycleReconciler.h"

#include "composer/PlayStateProjector.h"
#include "core/model/Protocol.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenTransientClock.h"
#include "core/screen/ScreenWire.h"

#include <utility>
#include <vector>

namespace dish::composer {

StreamLifecycleReconciler::StreamLifecycleReconciler(
    net::WifiConnectionManager* wifi, source::screen::IScreenControlTransport* transport,
    ScreenSessionRegistry* registry, MediaPipelineSupervisor* media,
    AudioVideoSettingsController* settings, MoonlightPlayCoordinator* moonlightPlay,
    InputOwnershipCoordinator* input, QObject* parent)
    : QObject(parent), wifi_(wifi), transport_(transport), registry_(registry), media_(media),
      settings_(settings), moonlightPlay_(moonlightPlay), input_(input) {}

dish::screen::ScreenSnapshot
StreamLifecycleReconciler::snapshotFor(const QString& connectionId) const {
    return buildScreenSnapshot(wifi_, connectionId, registry_->find(connectionId),
                               media_->viewerIdentity().tagHex());
}

void StreamLifecycleReconciler::stopSatelliteLocally() {
    media_->stopActiveStream(true);
    if (callbacks_.clearActiveStreamAppId) { callbacks_.clearActiveStreamAppId(); }
    settings_->clearLiveSessionOverride();
    if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
}

void StreamLifecycleReconciler::reconcileStream(const QString& connectionId,
                                                const models::ScreenStateDto& state) {
    const ScreenPcRecord* rec = registry_->find(connectionId);
    const bool activeForThisPc =
        media_->activeStream() != nullptr && media_->activeStream()->connectionId == connectionId;

    // MS-LIN-01 (Law MS-1): HTTP 201 grace immunity for active v8 streams so
    // legacy video.on == "none" never tears down a live v8 stream.
    if (rec != nullptr && !rec->activeMultiStreamId.isEmpty()) {
        std::vector<std::string> reportedOwnIds;
        if (state.multiStream.has_value()) {
            for (const auto& st : state.multiStream->streams) {
                if (st.streamId == rec->activeMultiStreamId) {
                    reportedOwnIds.push_back(st.streamId.toStdString());
                    if (st.audioChannels > 0 && activeForThisPc) {
                        media_->setLiveAudioChannels(static_cast<std::uint8_t>(st.audioChannels));
                    }
                    break;
                }
            }
        }
        reducer::ActiveV8Stream own;
        own.streamId = rec->activeMultiStreamId.toStdString();
        own.createdAtMs = rec->activeMultiStreamCreatedAtMs;
        own.hasVideo = rec->activeMultiStreamHasVideo;
        own.hasAudio = rec->activeMultiStreamHasAudio;
        if (reducer::reconcileOwnV8Stream(own, reportedOwnIds, state.multiStream.has_value(),
                                          registry_->nowMs()) ==
            reducer::ViewerReconcileAction::Keep) {
            if (activeForThisPc && state.stream.has_value() &&
                media_->activeStream()->streamId == state.stream->id) {
                bool decFailed = false;
                bool audFailed = false;
                media_->reconcileActiveStreamMedia(connectionId, state, decFailed, audFailed);
            }
            return;
        }
        registry_->ensure(connectionId).activeMultiStreamId.clear();
        if (activeForThisPc) { stopSatelliteLocally(); }
        return;
    }

    const auto snap = snapshotFor(connectionId);
    const std::uint32_t currentId = activeForThisPc ? media_->activeStream()->streamId : 0U;
    switch (dish::screen::viewerStepFor(snap, currentId)) {
    case dish::screen::ViewerStep::Idle:
        break;
    case dish::screen::ViewerStep::ReleaseForeignViewer:
        if (rec == nullptr || rec->writesInFlight == 0U) {
            const auto clearWrite =
                dish::screen::screenWriteFor(dish::screen::PlayAct::ReleaseForeignViewer, snap);
            if (!clearWrite.isEmpty() && callbacks_.sendSparseWrite) {
                callbacks_.sendSparseWrite(connectionId, clearWrite, false);
            }
        }
        break;
    case dish::screen::ViewerStep::Stop:
        if (activeForThisPc) { stopSatelliteLocally(); }
        break;
    case dish::screen::ViewerStep::StartOrKeep:
        reconcileStartOrKeep(connectionId, state, snap, activeForThisPc, currentId);
        break;
    case dish::screen::ViewerStep::ReopenNewStream:
        if (state.stream.has_value()) { startStreamFromDto(connectionId, *state.stream); }
        break;
    }
}

void StreamLifecycleReconciler::reconcileStartOrKeep(const QString& connectionId,
                                                     const models::ScreenStateDto& state,
                                                     const dish::screen::ScreenSnapshot& snap,
                                                     bool activeForThisPc,
                                                     std::uint32_t currentId) {
    if (activeForThisPc && state.stream.has_value() && currentId == state.stream->id) {
        bool decFailed = false;
        bool audFailed = false;
        media_->reconcileActiveStreamMedia(connectionId, state, decFailed, audFailed);
        if (decFailed) {
            auto& entry = registry_->ensure(connectionId);
            entry.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
            entry.localEndingSinceMs = registry_->nowMs();
            if (callbacks_.sendSparseWrite) {
                callbacks_.sendSparseWrite(
                    connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                    false);
            }
        }
        if (audFailed) {
            if (!media_->hasActiveVideo()) {
                registry_->emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
                if (callbacks_.sendSparseWrite) {
                    callbacks_.sendSparseWrite(connectionId,
                                               dish::screen::screenWriteFor(
                                                   dish::screen::PlayAct::SystemStoppedSound, snap),
                                               false);
                }
            } else {
                registry_->ensure(connectionId).soundFailedUntilMs =
                    registry_->nowMs() + dish::screen::kPlayBannerTransientMs;
            }
        }
    } else if (state.stream.has_value()) {
        startStreamFromDto(connectionId, *state.stream);
    }
}

void StreamLifecycleReconciler::startStreamFromDto(const QString& connectionId,
                                                   const models::ScreenStreamDto& stream) {
    releaseOtherActiveStream(connectionId);
    const auto fail =
        media_->startStream(connectionId, stream, settings_->probedAudioOutputChannels());
    if (fail == MediaPipelineSupervisor::StartFailureKind::CryptoOrPeerInvalid) {
        const auto* act = media_->activeStream();
        registry_->applyWriteFailure(
            connectionId, 422, QString::fromLatin1(proto::kErrNothingPlayable),
            !stream.video.has_value(), stream.video.has_value(),
            act != nullptr ? act->connectionId : QString(), act != nullptr && act->hasVideo);
        return;
    }
    if (fail == MediaPipelineSupervisor::StartFailureKind::VideoDecoderFailed) {
        auto& rec = registry_->ensure(connectionId);
        rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
        rec.localEndingSinceMs = registry_->nowMs();
        if (callbacks_.sendSparseWrite) {
            callbacks_.sendSparseWrite(
                connectionId,
                dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface,
                                             snapshotFor(connectionId)),
                false);
        }
        return;
    }
    if (fail == MediaPipelineSupervisor::StartFailureKind::AudioOutputFailed) {
        registry_->emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        if (callbacks_.sendSparseWrite) {
            callbacks_.sendSparseWrite(
                connectionId,
                dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound,
                                             snapshotFor(connectionId)),
                false);
        }
        return;
    }
    if (fail != MediaPipelineSupervisor::StartFailureKind::None) { return; }

    if (!stream.audio.has_value() && stream.video.has_value()) {
        const auto snap = snapshotFor(connectionId);
        if (snap.audioRoute == dish::screen::AudioRoute::Off) {
            registry_->ensure(connectionId).soundOffUntilMs =
                registry_->nowMs() + dish::screen::kPlayBannerTransientMs;
        } else if (snap.audioRoute == dish::screen::AudioRoute::Picture &&
                   (!snap.hostSoundKnown || snap.hostSoundSupported)) {
            registry_->ensure(connectionId).soundFailedUntilMs =
                registry_->nowMs() + dish::screen::kPlayBannerTransientMs;
        }
    }
    if (const ScreenPcRecord* rec = registry_->find(connectionId);
        rec != nullptr && rec->hasScreenState) {
        media_->updateActiveStreamMetadata(connectionId, rec->lastState);
    }
    media_->publishTelemetrySnapshot();
    if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
}

void StreamLifecycleReconciler::releaseOtherActiveStream(const QString& incomingConnId) {
    if (moonlightPlay_ != nullptr && moonlightPlay_->isPlayOpen() &&
        moonlightPlay_->activeHostUuid() != incomingConnId) {
        if (input_ != nullptr) { input_->resetSessionInputState(); }
        moonlightPlay_->stopPlay(true);
    }
    auto* act = media_->activeStream();
    if (act == nullptr || act->connectionId == incomingConnId || act->releaseSent) { return; }
    const QString prevConn = act->connectionId;
    if (const ScreenPcRecord* rec = registry_->find(prevConn);
        registry_->supportsMultiStream(prevConn) && rec != nullptr &&
        !rec->activeMultiStreamId.isEmpty() && transport_ != nullptr) {
        act->releaseSent = true;
        const QString sid = rec->activeMultiStreamId;
        registry_->ensure(prevConn).activeMultiStreamId.clear();
        transport_->deleteScreenStream(prevConn, sid, /*stopApp=*/false, this,
                                       [](int, bool, const QString&) {});
        return;
    }
    if ((act->hasVideo || act->hasAudio) && callbacks_.sendSparseWrite) {
        act->releaseSent = true;
        callbacks_.sendSparseWrite(
            prevConn,
            dish::screen::screenWriteFor(dish::screen::PlayAct::OtherPcTookSoundOrPicture,
                                         snapshotFor(prevConn)),
            false);
    }
}

void StreamLifecycleReconciler::handleAudioDeviceLost(const QString& connectionId,
                                                      bool soundAlone) {
    if (!soundAlone) {
        registry_->ensure(connectionId).soundOffUntilMs =
            registry_->nowMs() + dish::screen::kPlayBannerTransientMs;
    }
    if (callbacks_.sendSparseWrite) {
        callbacks_.sendSparseWrite(
            connectionId,
            dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound,
                                         snapshotFor(connectionId)),
            false);
    }
    Q_EMIT stateChanged();
}

void StreamLifecycleReconciler::handleFatalVideoDecoderFailure(const QString& connectionId) {
    const auto snap = snapshotFor(connectionId);
    const bool keepSoundAlone = media_->hasActiveAudio() &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    auto& rec = registry_->ensure(connectionId);
    rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
    rec.localEndingSinceMs = registry_->nowMs();
    if (keepSoundAlone) {
        media_->stopVideoDecoderOnly();
        if (callbacks_.sendSparseWrite) {
            callbacks_.sendSparseWrite(
                connectionId,
                dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap), false);
        }
        if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
    } else {
        stopSatelliteLocally();
        if (callbacks_.sendSparseWrite) {
            callbacks_.sendSparseWrite(
                connectionId,
                dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap), false);
        }
    }
    media_->updateMprisState();
    media_->updateSoundAloneTrayState();
    media_->updatePictureWakeHold();
    Q_EMIT stateChanged();
}

void StreamLifecycleReconciler::handleStreamEndedOnWire(const QString& connectionId,
                                                        std::uint8_t reasonWire) {
    if (dish::screen::endReasonFromWire(reasonWire) == dish::screen::EndReason::AdminStopped) {
        // ERR-WIRE-13: AdminStopped (14) is terminal StayDown — zero auto-rejoin.
        auto& rec = registry_->ensure(connectionId);
        rec.activeMultiStreamId.clear();
        rec.localPictureEnd = dish::screen::PlayEndKind::AdminStopped;
        rec.localEndingSinceMs = registry_->nowMs();
        stopSatelliteLocally();
        const QString pcName = callbacks_.pcDisplayName ? callbacks_.pcDisplayName(connectionId)
                                                        : registry_->pcDisplayName(connectionId);
        Q_EMIT adminStoppedStream(connectionId, pcName);
        Q_EMIT stateChanged();
        return;
    }
    const QString lang =
        callbacks_.acceptLanguage ? callbacks_.acceptLanguage() : QStringLiteral("en");
    registry_->fetchScreenState(connectionId, lang);
}

} // namespace dish::composer
