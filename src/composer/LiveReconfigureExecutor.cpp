// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenSessionCommandExecutor.h"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace dish::composer {

namespace {

template <typename Fn> auto guardedLiveExec(ScreenSessionCommandExecutor* owner, Fn&& fn) {
    return [self = QPointer<ScreenSessionCommandExecutor>(owner),
            fn = std::forward<Fn>(fn)](auto&&... args) {
        if (auto* const s = self.data()) { fn(*s, std::forward<decltype(args)>(args)...); }
    };
}

} // namespace

void ScreenSessionCommandExecutor::applyLiveSessionMode(
    const QString& connId, const dish::screen::ResolvedStreamSettings& before,
    const dish::screen::ResolvedStreamSettings& after) {
    if (after.effective.sessionMode == before.effective.sessionMode) { return; }
    if (after.effective.sessionMode != dish::screen::SessionModePreference::Auto) {
        input_->setPlayInputMode(after.effective.sessionMode ==
                                         dish::screen::SessionModePreference::Desktop
                                     ? QStringLiteral("desktop")
                                     : QStringLiteral("game"),
                                 true);
        return;
    }
    QString autoMode = QStringLiteral("game");
    if (const ScreenPcRecord* rec = registry_->find(connId);
        rec != nullptr && rec->hasScreenState && rec->lastState.app.has_value()) {
        const QString& curApp = rec->lastState.app->id;
        if (curApp == QLatin1String("desktop")) {
            autoMode = QStringLiteral("desktop");
        } else {
            for (const auto& a : rec->lastState.apps) {
                if (a.id == curApp &&
                    (a.sessionModeHint == QLatin1String("desktop") ||
                     a.kind == QLatin1String("desktop") || a.id == QLatin1String("desktop"))) {
                    autoMode = QStringLiteral("desktop");
                    break;
                }
            }
        }
    }
    input_->setPlayInputMode(autoMode, false);
}

void ScreenSessionCommandExecutor::applyLiveSettingsChange(
    const dish::screen::ResolvedStreamSettings& before,
    const dish::screen::ResolvedStreamSettings& after) {
    const bool mlOpen = moonlightPlay_ != nullptr && moonlightPlay_->isPlayOpen();
    const bool satActive = media_->activeStream() != nullptr;
    if (!mlOpen && !satActive) { return; }
    const auto path =
        dish::screen::classifyLiveReconfigurePath(before.effective, after.effective, mlOpen);
    if (path == dish::screen::LiveReconfigurePath::None) { return; }

    if (mlOpen) {
        if (after.effective.sessionMode != before.effective.sessionMode) {
            const bool isDesk =
                after.effective.sessionMode == dish::screen::SessionModePreference::Desktop ||
                (after.effective.sessionMode == dish::screen::SessionModePreference::Auto &&
                 moonlightPlay_->activeAppName().compare(QLatin1String("Desktop"),
                                                         Qt::CaseInsensitive) == 0);
            input_->setPlayInputMode(isDesk ? QStringLiteral("desktop") : QStringLiteral("game"),
                                     after.effective.sessionMode !=
                                         dish::screen::SessionModePreference::Auto);
        }
        if (path == dish::screen::LiveReconfigurePath::FastPath3) {
            settings_->beginReconfigure(QStringLiteral("switching"));
            if (!moonlightPlay_->reconfigurePlay(
                    AudioVideoSettingsController::buildMoonlightStreamConfig(
                        after, media_->videoCapabilities()))) {
                settings_->finishReconfigure(ReconfigureNoticeKind::RestartStreamToApply);
            }
        }
        Q_EMIT stateChanged();
        return;
    }

    if (transport_ == nullptr || media_->activeStream() == nullptr) { return; }
    const QString connId = media_->activeStream()->connectionId;
    const bool streamHasVideo = media_->activeStream()->hasVideo;
    if (streamHasVideo) { applyLiveSessionMode(connId, before, after); }

    if (path != dish::screen::LiveReconfigurePath::FastPath1) {
        if (const auto hostCaps = settings_->hostScreenCapsFor(connId);
            hostCaps.has_value() && hostCaps->hasD103Metadata &&
            !hostCaps->liveReconfigureSupported) {
            settings_->finishReconfigure(ReconfigureNoticeKind::AppliesOnNextLaunch);
            Q_EMIT stateChanged();
            return;
        }
    }

    const bool expectPill = path != dish::screen::LiveReconfigurePath::FastPath1;
    const QString pillLabel = path == dish::screen::LiveReconfigurePath::FastPath3
                                  ? QStringLiteral("switching")
                                  : QStringLiteral("applying");
    if (const ScreenPcRecord* rec = registry_->find(connId);
        registry_->supportsMultiStream(connId) && rec != nullptr &&
        !rec->activeMultiStreamId.isEmpty()) {
        models::MultiStreamPatchRequest patch;
        patch.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
            after, after.display.chroma444Supported);
        if (after.effective.soundStrategy != before.effective.soundStrategy) {
            patch.soundStrategy = QString::fromLatin1(
                dish::screen::soundStrategyWireToken(after.effective.soundStrategy).data());
        }
        if (after.effective.sessionMode != before.effective.sessionMode) {
            patch.sessionMode = QString::fromLatin1(
                dish::screen::sessionModeWireToken(after.effective.sessionMode).data());
        }
        if (expectPill) { settings_->beginReconfigure(pillLabel); }
        transport_->patchScreenStream(
            connId, rec->activeMultiStreamId, patch, lang(), this,
            guardedLiveExec(this, [connId, expectPill](ScreenSessionCommandExecutor& s,
                                                       const models::MultiStreamResponseDto& resp) {
                if (expectPill) {
                    s.settings_->finishReconfigure(
                        resp.ok() ? ReconfigureNoticeKind::None
                                  : ReconfigureNoticeKind::AppliesOnNextLaunch);
                }
                if (resp.ok()) {
                    if (resp.audioChannels > 0) {
                        s.media_->setLiveAudioChannels(
                            static_cast<std::uint8_t>(resp.audioChannels));
                    }
                    if (resp.fastPath == 3 && resp.stream.has_value() &&
                        resp.stream->media.has_value()) {
                        s.reconciler_->startStreamFromDto(connId, *resp.stream->media);
                    }
                    s.registry_->refreshMultiStreamState(connId, s.lang());
                }
                Q_EMIT s.stateChanged();
            }));
        Q_EMIT stateChanged();
        return;
    }

    models::ScreenWriteRequest req = AudioVideoSettingsController::buildLiveQuickSettingsWrite(
        after, after.display.chroma444Supported, streamHasVideo);
    if (path != dish::screen::LiveReconfigurePath::FastPath3) {
        req.keep = media_->activeStream()->streamId;
    }
    if (expectPill) {
        req.viewer = settings_->buildViewerOffer(connId, media_->ensureMediaSocketPort(),
                                                 media_->viewerIdentity().saltHex());
        settings_->beginReconfigure(pillLabel);
    }
    transport_->writeScreen(
        connId, req, lang(), this,
        guardedLiveExec(this, [connId, expectPill](ScreenSessionCommandExecutor& s,
                                                   const models::ScreenResponse& resp) {
            if (expectPill) {
                s.settings_->finishReconfigure(resp.ok()
                                                   ? ReconfigureNoticeKind::None
                                                   : ReconfigureNoticeKind::AppliesOnNextLaunch);
            }
            if (resp.ok()) { s.applyResponseToRegistry(connId, resp, false); }
            Q_EMIT s.stateChanged();
        }));
    Q_EMIT stateChanged();
}

void ScreenSessionCommandExecutor::setLocalSoundMuted(const QString& connectionId, bool muted) {
    if (connectionId.isEmpty() || media_->userLocalSoundMuted() == muted) { return; }
    media_->setUserLocalSoundMuted(muted);
    if (moonlightPlay_ != nullptr && moonlightPlay_->isPlayOpen() &&
        moonlightPlay_->activeHostUuid() == connectionId) {
        moonlightPlay_->setAudioMuted(muted);
    }
    Q_EMIT stateChanged();
    Q_EMIT statsChanged();
}

void ScreenSessionCommandExecutor::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                                    const QString& appName) {
    if (hostUuid.isEmpty() || moonlightPlay_ == nullptr) { return; }
    reconciler_->releaseOtherActiveStream(hostUuid);
    media_->stopActiveStream(true);
    if (callbacks_.setActiveStreamAppId) { callbacks_.setActiveStreamAppId(QString()); }
    input_->resetSessionInputState();
    settings_->clearLiveSessionOverride();
    const auto resolved = settings_->resolvedStreamSettingsFor(hostUuid, appId, false);
    const auto cfg = AudioVideoSettingsController::buildMoonlightStreamConfig(
        resolved, media_->videoCapabilities());
    if (callbacks_.bindUnboundPads) { static_cast<void>(callbacks_.bindUnboundPads(hostUuid)); }
    const bool isDesk =
        resolved.effective.sessionMode == dish::screen::SessionModePreference::Desktop ||
        (resolved.effective.sessionMode == dish::screen::SessionModePreference::Auto &&
         appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0);
    input_->setPlayInputMode(isDesk ? QStringLiteral("desktop") : QStringLiteral("game"),
                             resolved.effective.sessionMode !=
                                 dish::screen::SessionModePreference::Auto);
    moonlightPlay_->startPlay(hostUuid, appId, appName, cfg);
    if (callbacks_.onActivePlaybackChanged) { callbacks_.onActivePlaybackChanged(); }
}

void ScreenSessionCommandExecutor::lowerBitrateForCongestion(const QString& activePc,
                                                             const QString& activeApp, bool open) {
    const auto res = settings_->resolvedStreamSettingsFor(activePc, activeApp, true);
    const int kbps = res.effective.maxBitrateKbps > 0 ? res.effective.maxBitrateKbps : 40000;
    dish::screen::StreamSettingsOverride patch;
    patch.maxBitrateKbps = std::max(5000, kbps / 2);
    if (open) {
        settings_->applyLiveVideoSettings(patch, activePc, activeApp);
    } else {
        auto qs = settings_->quickSettings();
        qs.maxBitrateKbps = *patch.maxBitrateKbps;
        settings_->setQuickSettings(qs, activePc, activeApp);
    }
}

void ScreenSessionCommandExecutor::switchCodecToH264(const QString& activePc,
                                                     const QString& activeApp, bool open) {
    dish::screen::StreamSettingsOverride patch;
    patch.codec = dish::screen::CodecPreference::H264;
    if (open) {
        settings_->applyLiveVideoSettings(patch, activePc, activeApp);
    } else {
        auto qs = settings_->quickSettings();
        qs.codec = dish::screen::CodecPreference::H264;
        settings_->setQuickSettings(qs, activePc, activeApp);
    }
}

} // namespace dish::composer
