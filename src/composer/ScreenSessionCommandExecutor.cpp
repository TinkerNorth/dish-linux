// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenSessionCommandExecutor.h"

#include "composer/PlayStateProjector.h"
#include "core/reducer/ScreenSessionReducer.h"
#include "core/screen/ScreenTransientClock.h"

#include <QPointer>

#include <utility>

namespace dish::composer {

namespace {

template <typename Fn> auto guardedExec(ScreenSessionCommandExecutor* owner, Fn&& fn) {
    return [self = QPointer<ScreenSessionCommandExecutor>(owner),
            fn = std::forward<Fn>(fn)](auto&&... args) {
        if (auto* const s = self.data()) { fn(*s, std::forward<decltype(args)>(args)...); }
    };
}

auto applyStreamCb(ScreenSessionCommandExecutor* owner, const QString& connId) {
    return guardedExec(
        owner, [connId](ScreenSessionCommandExecutor& s, const models::MultiStreamResponseDto& r) {
            s.applyMultiStreamResponse(connId, r);
        });
}

auto refreshOnAckCb(ScreenSessionCommandExecutor* owner, const QString& connId,
                    ScreenSessionRegistry* reg, QString lang) {
    return guardedExec(owner, [connId, reg, lang = std::move(lang)](ScreenSessionCommandExecutor&,
                                                                    int, bool, const QString&) {
        if (reg != nullptr) { reg->refreshMultiStreamState(connId, lang); }
    });
}

auto refreshOnStreamCb(ScreenSessionCommandExecutor* owner, const QString& connId,
                       ScreenSessionRegistry* reg, QString lang) {
    return guardedExec(
        owner, [connId, reg, lang = std::move(lang)](ScreenSessionCommandExecutor&,
                                                     const models::MultiStreamResponseDto&) {
            if (reg != nullptr) { reg->refreshMultiStreamState(connId, lang); }
        });
}

void fillCreateOffer(models::MultiStreamCreateRequest& req, const QString& connectionId,
                     const QString& appId, AudioVideoSettingsController& settings,
                     MediaPipelineSupervisor& media, bool fillVirtualDims = false) {
    const auto resolved = settings.resolvedStreamSettingsFor(connectionId, appId, false);
    if (fillVirtualDims) {
        req.virtualWidth = resolved.resolvedWidth;
        req.virtualHeight = resolved.resolvedHeight;
        req.virtualRefreshHz = resolved.resolvedFps;
        req.virtualHdr10 = resolved.resolvedHdr10;
    }
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = settings.buildViewerOffer(connectionId, media.ensureMediaSocketPort(),
                                           media.viewerIdentity().saltHex());
    req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
        resolved, resolved.display.chroma444Supported);
}

std::vector<reducer::JoinStreamCandidate> toStreamCandidates(const ScreenPcRecord& rec) {
    std::vector<reducer::JoinStreamCandidate> out;
    out.reserve(static_cast<std::size_t>(rec.multiStreams.size()));
    for (const auto& st : rec.multiStreams) {
        out.push_back({st.streamId.toStdString(), st.displayId.toStdString()});
    }
    return out;
}

std::vector<reducer::JoinSessionCandidate> toSessionCandidates(const ScreenPcRecord& rec) {
    std::vector<reducer::JoinSessionCandidate> out;
    out.reserve(static_cast<std::size_t>(rec.sessions.size()));
    for (const auto& s : rec.sessions) {
        out.push_back({s.displayId.toStdString(), s.joinable, s.isOwn});
    }
    return out;
}

std::vector<reducer::JoinDisplayCandidate> toDisplayCandidates(const ScreenPcRecord& rec) {
    std::vector<reducer::JoinDisplayCandidate> out;
    out.reserve(static_cast<std::size_t>(rec.displays.size()));
    for (const auto& d : rec.displays) {
        out.push_back({d.id.toStdString(), d.attachCount, d.primary});
    }
    return out;
}

} // namespace

ScreenSessionCommandExecutor::ScreenSessionCommandExecutor(
    net::WifiConnectionManager* wifi, source::screen::IScreenControlTransport* transport,
    ScreenSessionRegistry* registry, CastSessionCoordinator* cast,
    MoonlightPlayCoordinator* moonlightPlay, MediaPipelineSupervisor* media,
    AudioVideoSettingsController* settings, InputOwnershipCoordinator* input,
    PowerLifecycleBridge* power, StreamLifecycleReconciler* reconciler, QObject* parent)
    : QObject(parent), wifi_(wifi), transport_(transport), registry_(registry), cast_(cast),
      moonlightPlay_(moonlightPlay), media_(media), settings_(settings), input_(input),
      power_(power), reconciler_(reconciler) {}

QString ScreenSessionCommandExecutor::lang() const {
    return callbacks_.acceptLanguage ? callbacks_.acceptLanguage() : QStringLiteral("en");
}

dish::screen::ScreenSnapshot
ScreenSessionCommandExecutor::snapshotFor(const QString& connectionId) const {
    return buildScreenSnapshot(wifi_, connectionId, registry_->find(connectionId),
                               media_->viewerIdentity().tagHex());
}

void ScreenSessionCommandExecutor::applyResponseToRegistry(const QString& connectionId,
                                                           const models::ScreenResponse& resp,
                                                           bool soundOnlyAct) {
    const auto* act = media_->activeStream();
    registry_->applyScreenResponse(connectionId, resp, soundOnlyAct,
                                   act != nullptr ? act->connectionId : QString(),
                                   act != nullptr && act->hasVideo);
}

void ScreenSessionCommandExecutor::sendSparseWrite(const QString& connectionId,
                                                   const dish::screen::SparseScreenWrite& write,
                                                   bool soundOnlyAct) {
    if (transport_ == nullptr || connectionId.isEmpty() || write.isEmpty()) { return; }
    models::ScreenWriteRequest req;
    if (write.app.has_value()) { req.app = QString::fromStdString(*write.app); }
    if (write.video.has_value()) { req.video = QString::fromStdString(*write.video); }
    if (write.audio.has_value()) { req.audio = QString::fromStdString(*write.audio); }
    if (write.keepStream && media_->activeStream() != nullptr &&
        media_->activeStream()->connectionId == connectionId) {
        const bool upgrading = write.video.has_value() && *write.video == "self" &&
                               media_->activeStream()->maxFrameBytes == 0U;
        if (!upgrading) { req.keep = media_->activeStream()->streamId; }
    }
    if (write.needsViewer) {
        req.viewer = settings_->buildViewerOffer(connectionId, media_->ensureMediaSocketPort(),
                                                 media_->viewerIdentity().saltHex());
        const QString curApp =
            callbacks_.currentPlayAppId ? callbacks_.currentPlayAppId() : QString();
        const auto resolved =
            settings_->resolvedStreamSettingsFor(connectionId, req.app.value_or(curApp), false);
        if (!resolved.effective.isDefaultAuto()) {
            req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
                resolved, resolved.display.chroma444Supported);
        }
        req.sessionMode = QString::fromLatin1(
            dish::screen::sessionModeWireToken(resolved.effective.sessionMode).data());
    }

    const bool videoAct = write.video.has_value() && *write.video == "self";
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    ++rec.writesInFlight;
    const bool sent = transport_->writeScreen(
        connectionId, req, lang(), this,
        guardedExec(this, [connectionId, soundOnlyAct, videoAct](ScreenSessionCommandExecutor& s,
                                                                 const models::ScreenResponse& r) {
            auto& entry = s.registry_->ensure(connectionId);
            if (entry.writesInFlight > 0U) { --entry.writesInFlight; }
            if (r.ok()) {
                s.applyResponseToRegistry(connectionId, r, soundOnlyAct);
            } else {
                const auto* act = s.media_->activeStream();
                s.registry_->applyWriteFailure(connectionId, r.httpStatus,
                                               r.error.value_or(QString()), soundOnlyAct, videoAct,
                                               act != nullptr ? act->connectionId : QString(),
                                               act != nullptr && act->hasVideo);
            }
        }));
    if (!sent && rec.writesInFlight > 0U) { --rec.writesInFlight; }
}

void ScreenSessionCommandExecutor::applyMultiStreamResponse(
    const QString& connectionId, const models::MultiStreamResponseDto& resp) {
    if (!resp.ok()) {
        const QString rawCode = resp.code.value_or(resp.error.value_or(QString()));
        const auto kind =
            reducer::parseMultiStreamErrorCode(rawCode.toStdString(), resp.httpStatus);
        if (reducer::shouldRevokeScreenGrant(resp.httpStatus, rawCode.toStdString())) {
            registry_->ensure(connectionId).grantWithdrawn = true;
        }
        Q_EMIT multiStreamErrorOccurred(connectionId, kind, resp.fallbackAttachDisplayId,
                                        resp.installedVersion, resp.bundledVersion);
        Q_EMIT stateChanged();
        return;
    }
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    if (resp.stream.has_value()) {
        const auto& st = *resp.stream;
        rec.activeMultiStreamId = st.streamId;
        rec.activeMultiStreamCreatedAtMs = registry_->nowMs();
        rec.activeMultiStreamDisplayId = !resp.displayId.isEmpty() ? resp.displayId : st.displayId;
        rec.activeMultiStreamHasVideo =
            st.hasVideo || (st.media.has_value() && st.media->video.has_value());
        rec.activeMultiStreamHasAudio =
            st.hasAudio || (st.media.has_value() && st.media->audio.has_value());
        rec.activeMultiStreamAudioRoute = st.audioRoute;
        rec.activeMultiStreamInputPolicy =
            !resp.inputPolicy.isEmpty() ? resp.inputPolicy : st.inputPolicy;
        if (st.media.has_value()) { reconciler_->startStreamFromDto(connectionId, *st.media); }
    }
    if (resp.legacyState.has_value()) {
        models::ScreenResponse synthetic;
        synthetic.state = resp.legacyState;
        synthetic.httpStatus = resp.httpStatus;
        synthetic.reachable = true;
        applyResponseToRegistry(connectionId, synthetic, false);
    }
    registry_->refreshMultiStreamState(connectionId, lang());
    Q_EMIT stateChanged();
}

void ScreenSessionCommandExecutor::joinExistingStream(const QString& connectionId,
                                                      const QString& streamOrDisplayId) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    reconciler_->releaseOtherActiveStream(connectionId);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    if (const ScreenPcRecord* rec = registry_->find(connectionId)) {
        req.displayId = QString::fromStdString(reducer::selectJoinTargetDisplayId(
            streamOrDisplayId.toStdString(), toStreamCandidates(*rec), toSessionCandidates(*rec),
            toDisplayCandidates(*rec)));
    }
    fillCreateOffer(req, connectionId, QString(), *settings_, *media_);
    transport_->createScreenStream(connectionId, req, lang(), this,
                                   applyStreamCb(this, connectionId));
}

void ScreenSessionCommandExecutor::createVirtualStream(const QString& connectionId,
                                                       const QString& appId) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr) {
        playApp(connectionId, appId.isEmpty() ? QStringLiteral("desktop") : appId);
        return;
    }
    reconciler_->releaseOtherActiveStream(connectionId);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("create_virtual");
    req.app = appId;
    fillCreateOffer(req, connectionId, appId, *settings_, *media_, true);
    transport_->createScreenStream(connectionId, req, lang(), this,
                                   applyStreamCb(this, connectionId));
}

void ScreenSessionCommandExecutor::createStreamOnPhysicalDisplay(const QString& connectionId,
                                                                 const QString& displayId,
                                                                 const QString& appId) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr ||
        displayId.isEmpty()) {
        playApp(connectionId, appId.isEmpty() ? QStringLiteral("desktop") : appId);
        return;
    }
    reconciler_->releaseOtherActiveStream(connectionId);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = displayId;
    fillCreateOffer(req, connectionId, appId, *settings_, *media_);
    transport_->createScreenStream(connectionId, req, lang(), this,
                                   applyStreamCb(this, connectionId));
}

void ScreenSessionCommandExecutor::takeOverStream(const QString& connectionId,
                                                  const QString& streamId, const QString& appId) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    reconciler_->releaseOtherActiveStream(connectionId);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    if (const ScreenPcRecord* rec = registry_->find(connectionId)) {
        req.displayId = QString::fromStdString(reducer::selectTakeOverTargetDisplayId(
            streamId.toStdString(), toStreamCandidates(*rec), toSessionCandidates(*rec)));
    }
    req.app = appId;
    req.takeOver = true;
    fillCreateOffer(req, connectionId, appId, *settings_, *media_);
    transport_->createScreenStream(connectionId, req, lang(), this,
                                   applyStreamCb(this, connectionId));
}

void ScreenSessionCommandExecutor::leaveMultiStream(const QString& connectionId, bool stopApp) {
    if (transport_ == nullptr || connectionId.isEmpty()) { return; }
    const QString sid = registry_->ensure(connectionId).activeMultiStreamId;
    registry_->ensure(connectionId).activeMultiStreamId.clear();
    media_->stopActiveStream(true);
    if (callbacks_.setActiveStreamAppId) { callbacks_.setActiveStreamAppId(QString()); }
    settings_->clearLiveSessionOverride();
    if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
    if (!sid.isEmpty() && registry_->supportsMultiStream(connectionId)) {
        transport_->deleteScreenStream(connectionId, sid, stopApp, this,
                                       refreshOnAckCb(this, connectionId, registry_, lang()));
    }
    Q_EMIT stateChanged();
}

void ScreenSessionCommandExecutor::setStreamInputPolicy(const QString& connectionId,
                                                        const QString& streamId,
                                                        const QString& targetDeviceId,
                                                        const QString& policy) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr) { return; }
    transport_->setStreamInputPolicy(connectionId, streamId, targetDeviceId, policy, this,
                                     refreshOnAckCb(this, connectionId, registry_, lang()));
}

void ScreenSessionCommandExecutor::setRosterPanicMute(const QString& connectionId, bool muted) {
    if (!registry_->supportsMultiStream(connectionId) || transport_ == nullptr) { return; }
    registry_->ensure(connectionId).panicMuteGuests = muted;
    Q_EMIT stateChanged();
    transport_->setRosterPanicMute(connectionId, muted, this,
                                   refreshOnAckCb(this, connectionId, registry_, lang()));
}

void ScreenSessionCommandExecutor::playApp(const QString& connectionId, const QString& appId) {
    if (transport_ == nullptr || connectionId.isEmpty() || appId.isEmpty()) { return; }
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    rec.localPictureEnd = dish::screen::PlayEndKind::None;
    const auto pc = transport_->knownPc(connectionId);
    if (!pc.has_value() || !pc->live) {
        rec.pendingPlayAppId = appId;
        transport_->connectIfKnown(connectionId);
        Q_EMIT stateChanged();
        return;
    }

    const auto write = dish::screen::screenWriteFor(dish::screen::PlayAct::TapTileOrPlayApp,
                                                    snapshotFor(connectionId), appId.toStdString());
    const bool openingHere = write.video.has_value() && *write.video == "self";
    const bool alreadyHere =
        media_->hasActiveVideo() && media_->activeStream()->connectionId == connectionId;
    if (callbacks_.bindUnboundPads) {
        const auto bound = callbacks_.bindUnboundPads(connectionId);
        if (!bound.empty() && !openingHere && !alreadyHere) {
            const QString pcName = callbacks_.pcDisplayName
                                       ? callbacks_.pcDisplayName(connectionId)
                                       : registry_->pcDisplayName(connectionId);
            Q_EMIT bindingsMade(connectionId, pcName, bound);
        }
    }
    if (openingHere) {
        reconciler_->releaseOtherActiveStream(connectionId);
        settings_->clearLiveSessionOverride();
    }
    if (callbacks_.setActiveStreamAppId) { callbacks_.setActiveStreamAppId(appId); }
    sendSparseWrite(connectionId, write, false);
    if (alreadyHere) { Q_EMIT raisePlayWindowRequested(); }
}

void ScreenSessionCommandExecutor::showScreenHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    registry_->ensure(connectionId).localPictureEnd = dish::screen::PlayEndKind::None;
    const bool alreadyHere =
        media_->hasActiveVideo() && media_->activeStream()->connectionId == connectionId;
    if (!alreadyHere) { reconciler_->releaseOtherActiveStream(connectionId); }
    const auto snap = snapshotFor(connectionId);
    if (alreadyHere) {
        if (snap.audioRoute == dish::screen::AudioRoute::Off) {
            sendSparseWrite(connectionId,
                            dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                            true);
        }
        Q_EMIT raisePlayWindowRequested();
        return;
    }
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::ShowHere, snap), false);
}

void ScreenSessionCommandExecutor::showScreenOn(const QString& connectionId,
                                                const QString& target) {
    if (connectionId.isEmpty() || target.isEmpty()) { return; }
    if (target == QLatin1String("none")) {
        stopScreen(connectionId);
        return;
    }
    if (target == QLatin1String("self")) {
        showScreenHere(connectionId);
        return;
    }
    if (callbacks_.bindUnboundPads) {
        const auto bound = callbacks_.bindUnboundPads(connectionId);
        if (!bound.empty()) {
            const QString pcName = callbacks_.pcDisplayName
                                       ? callbacks_.pcDisplayName(connectionId)
                                       : registry_->pcDisplayName(connectionId);
            Q_EMIT bindingsMade(connectionId, pcName, bound);
        }
    }
    cast_->recordRequestedCastTarget(connectionId, target);
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::ShowOnCast,
                                                 snapshotFor(connectionId), target.toStdString()),
                    false);
}

void ScreenSessionCommandExecutor::stopScreen(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    sendSparseWrite(
        connectionId,
        dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snapshotFor(connectionId)),
        false);
    if (media_->activeStream() != nullptr && media_->activeStream()->connectionId == connectionId &&
        media_->activeStream()->hasVideo) {
        media_->stopActiveStream(true);
        if (callbacks_.setActiveStreamAppId) { callbacks_.setActiveStreamAppId(QString()); }
        settings_->clearLiveSessionOverride();
        if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
        Q_EMIT stateChanged();
    }
}

void ScreenSessionCommandExecutor::toggleSoundHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = snapshotFor(connectionId);
    const bool alreadyHere = snap.audioRoute == dish::screen::AudioRoute::Device &&
                             dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    if (alreadyHere) {
        media_->clearPausedSoundConnectionId();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        false);
    } else {
        reconciler_->releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        true);
    }
}

void ScreenSessionCommandExecutor::setSoundRoute(const QString& connectionId,
                                                 const QString& route) {
    if (connectionId.isEmpty()) { return; }
    const std::string routeStd = route.toStdString();
    const std::string_view v8Sv = reducer::normalizeAudioRouteV8(routeStd);
    const QString v8Route = QString::fromUtf8(v8Sv.data(), static_cast<qsizetype>(v8Sv.size()));
    if (const ScreenPcRecord* rec = registry_->find(connectionId);
        registry_->supportsMultiStream(connectionId) && rec != nullptr &&
        !rec->activeMultiStreamId.isEmpty() && transport_ != nullptr &&
        reducer::isValidAudioRouteV8(v8Sv)) {
        auto& mut = registry_->ensure(connectionId);
        mut.mutedLocally = (v8Sv == "off" || v8Sv == "pc_only");
        mut.activeMultiStreamAudioRoute = v8Route;
        media_->setUserLocalSoundMuted(false);
        models::MultiStreamPatchRequest patch;
        patch.audioRoute = v8Route;
        transport_->patchScreenStream(connectionId, mut.activeMultiStreamId, patch, lang(), this,
                                      refreshOnStreamCb(this, connectionId, registry_, lang()));
        Q_EMIT stateChanged();
        return;
    }

    const auto snap = snapshotFor(connectionId);
    const std::string_view legacy = reducer::legacyAudioRouteForV8(v8Sv, routeStd);
    if (legacy == "self") {
        registry_->ensure(connectionId).mutedLocally = false;
        media_->setUserLocalSoundMuted(false);
        reconciler_->releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        true);
    } else if (legacy == "picture") {
        registry_->ensure(connectionId).mutedLocally = false;
        media_->setUserLocalSoundMuted(false);
        media_->clearPausedSoundConnectionId();
        const bool forLocalPic =
            media_->hasActiveVideo() && media_->activeStream()->connectionId == connectionId;
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        forLocalPic);
    } else if (legacy == "none") {
        registry_->ensure(connectionId).mutedLocally = true;
        media_->setUserLocalSoundMuted(false);
        media_->clearPausedSoundConnectionId();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundOff, snap), false);
    }
}

void ScreenSessionCommandExecutor::closeApp(const QString& connectionId, const QString& appId,
                                            bool force) {
    if (connectionId.isEmpty()) { return; }
    if (moonlightPlay_ != nullptr && moonlightPlay_->knowsHost(connectionId)) {
        moonlightPlay_->quitHostApp(connectionId);
        if (moonlightPlay_->isPlayOpen() && moonlightPlay_->activeHostUuid() == connectionId) {
            leavePlaySurface();
        }
        return;
    }
    if (transport_ == nullptr || appId.isEmpty()) { return; }
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    rec.stillRunningAppId.reset();
    rec.stillRunningAppName.clear();
    rec.stillRunningUntilMs = 0;
    rec.closingAppId = appId;
    rec.closingStartedMs = registry_->nowMs();
    ++rec.writesInFlight;
    Q_EMIT stateChanged();

    const bool sent = transport_->closeScreenApp(
        connectionId, appId, lang(), force, this,
        guardedExec(
            this, [connectionId](ScreenSessionCommandExecutor& s, const models::ScreenResponse& r) {
                auto& entry = s.registry_->ensure(connectionId);
                if (entry.writesInFlight > 0U) { --entry.writesInFlight; }
                if (r.ok()) { s.applyResponseToRegistry(connectionId, r, false); }
            }));
    if (!sent && rec.writesInFlight > 0U) { --rec.writesInFlight; }
}

void ScreenSessionCommandExecutor::leavePlaySurface() {
    if (power_->isReconnectingFromSleep()) {
        power_->clearSleepResume();
        Q_EMIT stateChanged();
        return;
    }
    if (moonlightPlay_ != nullptr && moonlightPlay_->isPlayOpen()) {
        input_->releaseAllPlayKeys();
        input_->resetSessionInputState();
        settings_->clearLiveSessionOverride();
        moonlightPlay_->stopPlay(true);
        if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
        return;
    }
    if (!media_->hasActiveVideo()) { return; }
    input_->releaseAllPlayKeys();
    const QString connId = media_->activeStream()->connectionId;
    const auto snap = snapshotFor(connId);
    const bool keepSoundAlone = media_->hasActiveAudio() &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    if (const ScreenPcRecord* rec = registry_->find(connId);
        registry_->supportsMultiStream(connId) && rec != nullptr &&
        !rec->activeMultiStreamId.isEmpty()) {
        if (keepSoundAlone && transport_ != nullptr) {
            media_->stopVideoDecoderOnly();
            auto& mut = registry_->ensure(connId);
            mut.activeMultiStreamHasVideo = false;
            models::MultiStreamPatchRequest patch;
            patch.displayMode = QStringLiteral("none");
            patch.audioRoute = QStringLiteral("device_only");
            transport_->patchScreenStream(connId, mut.activeMultiStreamId, patch, lang(), this,
                                          refreshOnStreamCb(this, connId, registry_, lang()));
            if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
            Q_EMIT stateChanged();
            return;
        }
        leaveMultiStream(connId, false);
        return;
    }
    if (keepSoundAlone) {
        media_->stopVideoDecoderOnly();
        sendSparseWrite(connId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        false);
        if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
        Q_EMIT stateChanged();
        return;
    }
    stopScreen(connId);
}

void ScreenSessionCommandExecutor::stopSoundAlone() {
    QString connId;
    if (media_->activeStream() != nullptr && !media_->activeStream()->hasVideo &&
        media_->activeStream()->hasAudio) {
        connId = media_->activeStream()->connectionId;
        media_->stopActiveStream(true);
    }
    media_->clearPausedSoundConnectionId();
    media_->updateMprisState();
    media_->updateSoundAloneTrayState();
    if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
    if (connId.isEmpty()) { return; }
    if (const ScreenPcRecord* rec = registry_->find(connId);
        registry_->supportsMultiStream(connId) && rec != nullptr &&
        !rec->activeMultiStreamId.isEmpty() && transport_ != nullptr) {
        const QString sid = rec->activeMultiStreamId;
        registry_->ensure(connId).activeMultiStreamId.clear();
        transport_->deleteScreenStream(connId, sid, false, this,
                                       refreshOnAckCb(this, connId, registry_, lang()));
        Q_EMIT stateChanged();
        return;
    }
    sendSparseWrite(connId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound,
                                                 snapshotFor(connId)),
                    false);
    Q_EMIT stateChanged();
}

} // namespace dish::composer
