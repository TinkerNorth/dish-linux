// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenSessionRegistry.h"

#include "core/model/Protocol.h"
#include "core/screen/ScreenTransientClock.h"
#include "core/screen/ScreenWire.h"

#include <QPointer>
#include <QSet>

#include <utility>

namespace dish::composer {

namespace {

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

} // namespace

ScreenSessionRegistry::ScreenSessionRegistry(source::screen::IScreenControlTransport* transport,
                                             const ports::IClock* clock, QObject* parent,
                                             const arch::Observable<ActivePlayTarget>* targetObs)
    : QObject(parent), transport_(transport), clock_(clock != nullptr ? clock : &defaultClock_),
      targetObs_(targetObs) {}

const ScreenPcRecord* ScreenSessionRegistry::find(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    return it != records_.constEnd() ? &(*it) : nullptr;
}

QString ScreenSessionRegistry::pcDisplayName(const QString& connectionId) const {
    if (transport_ != nullptr) {
        if (const auto pc = transport_->knownPc(connectionId); pc.has_value()) {
            if (!pc->name.isEmpty()) { return pc->name; }
            if (!pc->address.isEmpty()) { return pc->address; }
        }
    }
    return connectionId;
}

bool ScreenSessionRegistry::supportsMultiStream(const QString& connectionId) const {
    return transport_ != nullptr && transport_->supportsMultiStream(connectionId);
}

void ScreenSessionRegistry::setMainWindowVisible(bool visible) {
    if (mainWindowVisible_ == visible) { return; }
    mainWindowVisible_ = visible;
    if (visible && pendingSoundEndNotice_ != dish::screen::SoundEndNotice::None) {
        const auto notice = pendingSoundEndNotice_;
        const std::int64_t ageMs = nowMs() - pendingSoundEndAtMs_;
        pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
        pendingSoundEndAtMs_ = 0;
        if (ageMs < dish::screen::kLocalEndingExpiryMs) { Q_EMIT soundEndedNotice(notice); }
    }
}

void ScreenSessionRegistry::emitSoundEnding(dish::screen::SoundEndNotice notice) {
    if (notice == dish::screen::SoundEndNotice::None) { return; }
    if (!mainWindowVisible_) {
        pendingSoundEndNotice_ = notice;
        pendingSoundEndAtMs_ = nowMs();
        return;
    }
    Q_EMIT soundEndedNotice(notice);
}

void ScreenSessionRegistry::clearPendingSoundEndNotice() noexcept {
    pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    pendingSoundEndAtMs_ = 0;
}

void ScreenSessionRegistry::fetchScreenState(const QString& connectionId,
                                             const QString& acceptLanguage) {
    if (transport_ == nullptr || connectionId.isEmpty()) { return; }
    const bool sent = transport_->fetchScreen(
        connectionId, acceptLanguage, this,
        [self = QPointer<ScreenSessionRegistry>(this),
         connectionId](const models::ScreenResponse& resp) {
            auto* const s = self.data();
            if (s == nullptr) { return; }
            if (!resp.ok() || !resp.state.has_value()) {
                if (auto it = s->records_.find(connectionId); it != s->records_.end()) {
                    it->lastRequestedEpoch.reset();
                }
            }
            const ActivePlayTarget tgt =
                s->targetObs_ != nullptr ? s->targetObs_->value() : ActivePlayTarget{};
            s->applyScreenResponse(connectionId, resp, /*fromSoundOnlyAct=*/false,
                                   tgt.satelliteConnId, tgt.satelliteHasVideo);
        });
    if (!sent) {
        if (auto it = records_.find(connectionId); it != records_.end()) {
            it->lastRequestedEpoch.reset();
        }
    }
}

void ScreenSessionRegistry::refreshMultiStreamState(const QString& connectionId,
                                                    const QString& acceptLanguage) {
    if (!supportsMultiStream(connectionId) || transport_ == nullptr) { return; }
    fetchScreenState(connectionId, acceptLanguage);
    transport_->fetchScreenStreams(
        connectionId, this,
        [self = QPointer<ScreenSessionRegistry>(this),
         connectionId](const models::MultiStreamListResponseDto& resp) {
            auto* const s = self.data();
            if (s == nullptr || !resp.ok()) { return; }
            const ActivePlayTarget tgt =
                s->targetObs_ != nullptr ? s->targetObs_->value() : ActivePlayTarget{};
            s->applyMultiStreamList(connectionId, resp, tgt.satelliteConnId, tgt.satelliteStreamId);
            Q_EMIT s->stateChanged();
        });
    transport_->fetchScreenDisplays(connectionId, this,
                                    [self = QPointer<ScreenSessionRegistry>(this),
                                     connectionId](const models::ScreenDisplaysResponseDto& resp) {
                                        auto* const s = self.data();
                                        if (s == nullptr || !resp.ok()) { return; }
                                        ScreenPcRecord& rec = s->records_[connectionId];
                                        rec.displays = resp.displays;
                                        rec.vdd = resp.driver;
                                        rec.virtualDisplayAvailable = resp.virtualDisplayAvailable;
                                        rec.maxVirtualDisplays = resp.maxVirtualDisplays;
                                        rec.activeVirtualDisplays = resp.activeVirtualDisplays;
                                        if (!resp.separateScreenReason.isEmpty()) {
                                            rec.separateScreenReason = resp.separateScreenReason;
                                        }
                                        if (!resp.virtualDisplayUnavailableReason.isEmpty()) {
                                            rec.virtualDisplayUnavailableReason =
                                                resp.virtualDisplayUnavailableReason;
                                        }
                                        Q_EMIT s->stateChanged();
                                    });
}

void ScreenSessionRegistry::onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch,
                                                 const QString& acceptLanguage) {
    ScreenPcRecord& rec = records_[connectionId];
    if (rec.lastRequestedEpoch == std::optional<std::uint32_t>(epoch) && rec.hasScreenState) {
        return;
    }
    rec.lastRequestedEpoch = epoch;
    fetchScreenState(connectionId, acceptLanguage);
}

bool ScreenSessionRegistry::syncWithPool(const QString& activeStreamConnId,
                                         bool activeStreamHasVideo, const QString& acceptLanguage) {
    if (transport_ == nullptr) { return false; }
    bool changed = false;
    const auto knownPcs = transport_->knownPcs();
    QSet<QString> knownIds;
    knownIds.reserve(static_cast<qsizetype>(knownPcs.size()));
    for (const auto& pc : knownPcs) { knownIds.insert(pc.id); }

    for (const auto& pc : knownPcs) {
        const QString& id = pc.id;
        if (pc.live) { Q_EMIT pcBecameLive(id); }
        const bool everGranted = pc.rememberedScreenGranted || pc.screenGrantedNow;
        if (!everGranted && !records_.contains(id)) { continue; }

        ScreenPcRecord& rec = records_[id];
        if (pc.screenGrantedNow) {
            if (!rec.grantedThisRun) { changed = true; }
            rec.grantedThisRun = true;
            rec.grantWithdrawn = false;
            if (!rec.hasScreenState && pc.live) { fetchScreenState(id, acceptLanguage); }
            if (rec.pendingPlayAppId.has_value() && pc.live) {
                const QString pendingApp = *rec.pendingPlayAppId;
                rec.pendingPlayAppId.reset();
                Q_EMIT pendingPlayReady(id, pendingApp);
            }
        } else if (pc.screenGrantAsked && !pc.screenGrantedNow) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            rec.activeMultiStreamId.clear();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            Q_EMIT clearPausedSoundRequested(id);
            if (activeStreamConnId == id) {
                Q_EMIT screenGrantRevoked(id);
                changed = true;
            }
        } else if (!pc.live) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            rec.activeMultiStreamId.clear();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            Q_EMIT clearPausedSoundRequested(id);
            if (activeStreamConnId == id) {
                if (activeStreamHasVideo) {
                    rec.localPictureEnd = dish::screen::PlayEndKind::ConnectionLost;
                    rec.localEndingSinceMs = nowMs();
                } else {
                    emitSoundEnding(dish::screen::SoundEndNotice::ConnectionLost);
                }
                Q_EMIT pcDisconnected(id, activeStreamHasVideo);
                changed = true;
            }
        }
    }

    for (auto it = records_.begin(); it != records_.end();) {
        if (!knownIds.contains(it.key())) {
            const QString removedId = it.key();
            it = records_.erase(it);
            Q_EMIT pcRemoved(removedId);
            changed = true;
        } else {
            ++it;
        }
    }
    return changed;
}

void ScreenSessionRegistry::migrateConnectionId(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    if (records_.contains(oldId)) { records_.insert(newId, records_.take(oldId)); }
}

void ScreenSessionRegistry::applyMultiStreamList(const QString& connectionId,
                                                 const models::MultiStreamListResponseDto& ms,
                                                 const QString& activeStreamConnId,
                                                 std::uint32_t activeStreamNum) {
    ScreenPcRecord& rec = records_[connectionId];
    rec.multiStreams = ms.streams;
    if (!ms.sessions.isEmpty()) { rec.sessions = ms.sessions; }
    if (!ms.displays.isEmpty()) { rec.displays = ms.displays; }
    if (!ms.roster.isEmpty()) { rec.roster = ms.roster; }
    rec.callerRole = ms.callerRole;
    rec.isAdmin = ms.isAdmin;
    rec.panicMuteGuests = ms.panicMuteGuests;
    rec.maxVirtualDisplays = ms.maxVirtualDisplays;
    rec.activeVirtualDisplays = ms.activeVirtualDisplays;
    rec.activeViewerCount = ms.activeViewerCount;
    rec.activeVideoStreams = ms.activeVideoStreams;
    rec.otherActiveVideoStreams = ms.otherActiveVideoStreams;
    rec.canJoinActiveStream = ms.canJoinActiveStream;
    rec.canStartSeparateScreen = ms.canStartSeparateScreen;
    rec.canCreateVirtualDisplay = ms.canCreateVirtualDisplay;
    rec.hasUnusedPhysicalDisplay = ms.hasUnusedPhysicalDisplay;
    if (!ms.separateScreenReason.isEmpty()) { rec.separateScreenReason = ms.separateScreenReason; }
    if (!ms.virtualDisplayUnavailableReason.isEmpty()) {
        rec.virtualDisplayUnavailableReason = ms.virtualDisplayUnavailableReason;
    }

    // MS-LIN-05: adopt activeMultiStreamId when mirrored in multiStream.streams[].
    if (rec.activeMultiStreamId.isEmpty() && activeStreamConnId == connectionId &&
        activeStreamNum != 0U) {
        for (const auto& st : ms.streams) {
            if (st.isOwnStream || st.streamIdNum == activeStreamNum) {
                rec.activeMultiStreamId = st.streamId;
                rec.activeMultiStreamDisplayId = st.displayId;
                rec.activeMultiStreamHasVideo = st.hasVideo;
                rec.activeMultiStreamHasAudio = st.hasAudio;
                rec.activeMultiStreamAudioRoute = st.audioRoute;
                rec.activeMultiStreamInputPolicy = st.inputPolicy;
                rec.activeMultiStreamCreatedAtMs = nowMs();
                break;
            }
        }
    }
}

void ScreenSessionRegistry::applyScreenResponse(const QString& connectionId,
                                                const models::ScreenResponse& resp,
                                                bool fromSoundOnlyAct,
                                                const QString& activeStreamConnId,
                                                bool activeStreamHasVideo) {
    ScreenPcRecord& rec = records_[connectionId];
    // ERR-WIRE-08 / MS-4: ONLY HTTP 403 + code == "SCREEN_NOT_GRANTED" revokes grant.
    if (reducer::shouldRevokeScreenGrant(resp.httpStatus,
                                         resp.code.value_or(QString()).toStdString())) {
        rec.grantWithdrawn = true;
        rec.lastRequestedEpoch.reset();
        rec.activeMultiStreamId.clear();
        Q_EMIT clearPausedSoundRequested(connectionId);
        Q_EMIT screenGrantRevoked(connectionId);
        Q_EMIT stateChanged();
        return;
    }
    if (!resp.ok() || !resp.state.has_value()) {
        if (resp.httpStatus >= 400) {
            applyWriteFailure(connectionId, resp.httpStatus, resp.error.value_or(QString()),
                              fromSoundOnlyAct, !fromSoundOnlyAct, activeStreamConnId,
                              activeStreamHasVideo);
        }
        return;
    }

    const models::ScreenStateDto& state = *resp.state;
    if (rec.hasScreenState && dish::screen::isNewer32(rec.lastState.epoch, state.epoch)) { return; }

    if (state.sessionMode == QLatin1String("desktop")) {
        Q_EMIT autoInputModeHint(true);
    } else if (state.sessionMode == QLatin1String("game")) {
        Q_EMIT autoInputModeHint(false);
    } else if (state.app.has_value()) {
        Q_EMIT autoInputModeHint(state.app->id == QLatin1String("desktop"));
    }

    const QString prevAudioRoute = rec.hasScreenState ? rec.lastState.audio.route : QString();
    rec.lastState = state;
    rec.hasScreenState = true;
    rec.grantWithdrawn = false;
    rec.grantedThisRun = true;
    rec.lastRequestedEpoch = state.epoch;
    if (!state.apps.isEmpty()) { rec.rememberedApps = state.apps; }
    if (state.multiStream.has_value()) {
        const std::uint32_t streamNum =
            (targetObs_ != nullptr && targetObs_->value().satelliteConnId == connectionId)
                ? targetObs_->value().satelliteStreamId
                : 0U;
        applyMultiStreamList(connectionId, *state.multiStream, activeStreamConnId, streamNum);
    }
    if (transport_ != nullptr) { transport_->updateClientScreenEpoch(connectionId, state.epoch); }

    const bool pcStoppedEverything =
        !state.app.has_value() ||
        (state.video.on == QLatin1String("none") && state.audio.on == QLatin1String("none"));
    if (state.audio.on == QLatin1String("self") && state.audio.route != QLatin1String("none")) {
        rec.mutedLocally = false;
    }
    if (pcStoppedEverything || state.video.on == QLatin1String("self") ||
        state.audio.on == QLatin1String("other") || state.audio.on == QLatin1String("self")) {
        Q_EMIT clearPausedSoundRequested(connectionId);
    }

    if (rec.closingAppId.has_value()) {
        bool stillRunning = false;
        for (const auto& app : state.apps) {
            if (app.id == *rec.closingAppId && app.running) {
                stillRunning = true;
                if (app.closeState == QLatin1String("stillRunning")) {
                    rec.closingAppId.reset();
                    rec.stillRunningAppId = app.id;
                    rec.stillRunningAppName = app.name;
                }
                break;
            }
        }
        if (!stillRunning) { rec.closingAppId.reset(); }
    }
    for (const auto& app : state.apps) {
        if (app.running && app.closeState == QLatin1String("stillRunning") &&
            !isDesktopAppDto(app)) {
            rec.stillRunningAppId = app.id;
            rec.stillRunningAppName = app.name;
            break;
        }
    }
    if (rec.stillRunningAppId.has_value()) {
        bool foundRunning = false;
        for (const auto& app : state.apps) {
            if (app.id == *rec.stillRunningAppId && app.running) {
                foundRunning = true;
                break;
            }
        }
        if (!foundRunning || !state.app.has_value()) {
            rec.stillRunningAppId.reset();
            rec.stillRunningAppName.clear();
        }
    }

    if (state.ended.has_value() && state.ended->what == QLatin1String("picture") &&
        state.ended->reason == QLatin1String("adminStopped")) {
        rec.activeMultiStreamId.clear();
        rec.localPictureEnd = dish::screen::PlayEndKind::AdminStopped;
        rec.localEndingSinceMs = nowMs();
        Q_EMIT adminStoppedStream(connectionId, pcDisplayName(connectionId));
    }

    if (state.ended.has_value() && state.ended->what == QLatin1String("sound") &&
        state.ended->epoch != rec.lastSoundEndingEpoch) {
        rec.lastSoundEndingEpoch = state.ended->epoch;
        Q_EMIT clearPausedSoundRequested(connectionId);
        emitSoundEnding(dish::screen::soundEndNoticeFor(state.ended->reason.toStdString()));
    }

    const bool openHereNow = (activeStreamConnId == connectionId && activeStreamHasVideo) ||
                             state.video.on == QLatin1String("self");
    if (openHereNow && state.audio.route == QLatin1String("none") &&
        prevAudioRoute != QLatin1String("none")) {
        rec.soundOffUntilMs = nowMs() + dish::screen::kPlayBannerTransientMs;
    }

    if (fromSoundOnlyAct && state.app.has_value() && state.audio.on != QLatin1String("self")) {
        if (openHereNow) {
            rec.soundFailedUntilMs = nowMs() + dish::screen::kPlayBannerTransientMs;
        } else {
            emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }

    Q_EMIT streamReconcileRequested(connectionId, state);
    Q_EMIT stateChanged();
}

void ScreenSessionRegistry::applyWriteFailure(const QString& connectionId, int httpStatus,
                                              const QString& errCode, bool soundOnlyAct,
                                              bool videoAct, const QString& activeStreamConnId,
                                              bool activeStreamHasVideo) {
    ScreenPcRecord& rec = records_[connectionId];
    const bool openHere = activeStreamHasVideo && activeStreamConnId == connectionId;
    if (httpStatus == 404 && errCode == QLatin1String(proto::kErrUnknownApp)) {
        rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotStart;
        rec.localEndingSinceMs = nowMs();
    } else if (httpStatus == 404 && errCode == QLatin1String(proto::kErrUnknownTarget)) {
        const QString deadId = rec.lastRequestedCastTargetId;
        QString deadName = rec.lastRequestedCastTargetName;
        if (!deadId.isEmpty()) {
            for (qsizetype i = rec.castTargets.targets.size() - 1; i >= 0; --i) {
                if (rec.castTargets.targets[i].id == deadId) {
                    if (deadName.isEmpty()) { deadName = rec.castTargets.targets[i].name; }
                    rec.castTargets.targets.removeAt(i);
                }
            }
        }
        rec.lastRequestedCastTargetId.clear();
        rec.lastRequestedCastTargetName.clear();
        Q_EMIT castTargetUnavailable(connectionId, deadName);
    } else if (httpStatus == 422 && errCode == QLatin1String(proto::kErrNothingPlayable)) {
        if (soundOnlyAct) {
            if (openHere) {
                rec.soundFailedUntilMs = nowMs() + dish::screen::kPlayBannerTransientMs;
            } else {
                emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
            }
        } else if (videoAct) {
            rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
            rec.localEndingSinceMs = nowMs();
        }
    } else if (soundOnlyAct) {
        if (openHere) {
            rec.soundFailedUntilMs = nowMs() + dish::screen::kPlayBannerTransientMs;
        } else {
            emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }
    Q_EMIT stateChanged();
}

bool ScreenSessionRegistry::tickTransientTimeouts(const QString& activeVideoConnId) {
    const std::int64_t now = nowMs();
    bool changed = false;
    for (auto it = records_.begin(); it != records_.end(); ++it) {
        auto& record = it.value();
        const dish::screen::ScreenTransientTimers timers{
            record.closingAppId.has_value(), record.closingStartedMs, record.stillRunningUntilMs,
            record.soundFailedUntilMs,       record.soundOffUntilMs,  record.localPictureEnd,
            record.localEndingSinceMs,
        };
        const auto outcome = dish::screen::evaluateScreenTransientTimers(timers, now);
        if (!outcome.anyChanged()) { continue; }
        if (outcome.closingTimedOut && record.closingAppId.has_value()) {
            const QString timedOutId = *record.closingAppId;
            record.closingAppId.reset();
            if (!activeVideoConnId.isEmpty() && activeVideoConnId == it.key()) {
                QString appName;
                for (const auto& app : record.lastState.apps) {
                    if (app.id == timedOutId) {
                        appName = app.name;
                        break;
                    }
                }
                record.stillRunningAppId = timedOutId;
                record.stillRunningAppName = appName;
            }
        }
        if (outcome.stillRunningExpired) { record.stillRunningUntilMs = 0; }
        if (outcome.soundFailedExpired) { record.soundFailedUntilMs = 0; }
        if (outcome.soundOffExpired) { record.soundOffUntilMs = 0; }
        if (outcome.localEndingExpired) {
            record.localPictureEnd = dish::screen::PlayEndKind::None;
        }
        changed = true;
    }
    return changed;
}

void ScreenSessionRegistry::dismissStillRunningBanner(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    auto it = records_.find(connectionId);
    if (it == records_.end()) { return; }
    if (!it->stillRunningAppId.has_value() && it->stillRunningUntilMs == 0) { return; }
    it->stillRunningAppId.reset();
    it->stillRunningAppName.clear();
    it->stillRunningUntilMs = 0;
    Q_EMIT stateChanged();
}

void ScreenSessionRegistry::cancelPendingPlay(const QString& connectionId) {
    auto it = records_.find(connectionId);
    if (it != records_.end() && it->pendingPlayAppId.has_value()) {
        it->pendingPlayAppId.reset();
        Q_EMIT stateChanged();
    }
}

} // namespace dish::composer
