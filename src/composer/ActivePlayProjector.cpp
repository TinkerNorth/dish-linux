// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PlayStateProjector.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/screen/ScreenTransientClock.h"
#include "source/screen/ScreenAudioOutput.h"

#include <algorithm>

namespace dish::composer {

namespace {

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

void projectMoonlightPlay(ActivePlayView& out, const ActivePlayProjectionContext& ctx,
                          const source::screen::PictureStats& pic) {
    const auto& ml = ctx.moonlight;
    const bool muted = ctx.media != nullptr && ctx.media->userLocalSoundMuted();
    out.isMoonlight = true;
    out.connectionId = ml.hostUuid;
    out.pcName = ml.pcName;
    out.appId = ml.appId;
    out.appName = ml.appName;
    out.appIsDesktop = ml.appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
    out.hasFirstFrame = ctx.media != nullptr && ctx.media->frameExchange()->frameCount() > 0ULL;
    out.mutedLocally = muted;
    out.userLocalSoundMuted = muted;
    out.hostSoundSupported = true;
    out.audioReceiving = true;
    out.soundPlaying = !muted;
    if (ctx.settings != nullptr) {
        out.soundChannels = ctx.settings->resolvedStreamSettingsFor(ml.hostUuid, ml.appId, true)
                                .resolvedAudioChannels;
    }
    out.pillSoundAction =
        muted ? dish::screen::PlayPillSoundAction::Unmute : dish::screen::PlayPillSoundAction::Mute;
    out.hdrActive = ml.hdrActive;
    out.hdrMaxLuminanceNits = static_cast<int>(ml.hdrMeta.maxDisplayLuminance);
    out.hdrMinLuminanceTenThousandths = static_cast<int>(ml.hdrMeta.minDisplayLuminance);
    out.hdrMaxCll = static_cast<int>(ml.hdrMeta.maxContentLightLevel);
    out.hdrMaxFall = static_cast<int>(ml.hdrMeta.maxFrameAverageLightLevel);
    if (out.reconfigureStatus.isEmpty() && ml.reconfiguring) {
        out.reconfigureStatus = QStringLiteral("switching");
    }
    out.telemetryInput.width = static_cast<int>(pic.width);
    out.telemetryInput.height = static_cast<int>(pic.height);
    if (pic.fps10x > 0U) {
        out.telemetryInput.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
    } else if (ml.counters != nullptr) {
        out.telemetryInput.fps =
            static_cast<int>(ml.counters->shownPerSecond.load(std::memory_order_relaxed));
    }
    out.telemetryInput.codec = "moonlight";
    if (ml.counters != nullptr) {
        const std::uint64_t latUs = ml.counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            out.telemetryInput.latencyUs = latUs;
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            out.telemetryInput.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }
        const std::uint64_t rttUs = ml.counters->roundTripUs.load(std::memory_order_relaxed);
        if (rttUs != dish::screen::kUnknownUs) { out.telemetryInput.roundTripUs = rttUs; }
        const std::uint16_t dec10 = ml.counters->decode10us.load(std::memory_order_relaxed);
        if (dec10 > 0U) { out.telemetryInput.decodeUs = static_cast<std::uint64_t>(dec10) * 10ULL; }
        out.telemetryInput.bitsPerSecond =
            ml.counters->bitsPerSecond.load(std::memory_order_relaxed);
    } else if (pic.width > 0U && pic.delayMs > 0U) {
        out.telemetryInput.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
    }
    out.telemetryInput.audio =
        muted ? dish::screen::TelemetryAudioState::Off : dish::screen::TelemetryAudioState::On;
}

void projectSatelliteAudioFields(ActivePlayView& out, const ActivePlayProjectionContext& ctx,
                                 const MediaPipelineSupervisor::ActiveStream& act,
                                 const ScreenPcRecord* rec) {
    out.audioReceiving = act.hasAudio && act.audio != nullptr;
    out.soundPlaying = out.audioReceiving && act.audio->isPlaying();
    out.soundBackend =
        out.audioReceiving
            ? QString::fromLatin1(source::screen::audioOutputBackendName(act.audio->backend()))
            : QString();
    out.soundChannels = act.audioChannels;
    out.soundWaitingFrames = out.audioReceiving ? static_cast<int>(act.audio->waitingFrames()) : 0;
    out.soundWantedFrames = out.audioReceiving ? static_cast<int>(act.audio->wantedFrames()) : 0;
    out.soundUnderruns = out.audioReceiving ? static_cast<int>(act.audio->underruns()) : 0;
    out.audioRoute = QStringLiteral("with_stream");

    if (ctx.wifi != nullptr) {
        if (const auto* conn = ctx.wifi->get(act.connectionId); conn != nullptr) {
            if (const auto& optCaps = conn->lastCapabilities(); optCaps.has_value()) {
                const auto& snd = optCaps->hostSoundDetail;
                out.soundStrategyActive = snd.strategyActive;
                out.hostSoundPeriodMs = snd.periodMs;
                const QString cfg = snd.strategyConfigured.trimmed();
                out.soundStrategyLockedByHost =
                    !cfg.isEmpty() && cfg.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0;
            }
        }
    }
    if (rec != nullptr && rec->hasScreenState) {
        const auto& st = rec->lastState;
        out.audioPlace = st.audio.on;
        out.audioCastName = st.audio.name;
        if (!st.audio.route.isEmpty()) {
            out.audioRoute = (st.audio.route == QLatin1String("picture"))
                                 ? QStringLiteral("with_stream")
                                 : (st.audio.route == QLatin1String("none")
                                        ? QStringLiteral("off")
                                        : (st.audio.route == QLatin1String("device")
                                               ? QStringLiteral("device_only")
                                               : st.audio.route));
        }
        if (st.stream.has_value()) {
            if (st.stream->audio.has_value()) {
                const auto& aud = *st.stream->audio;
                if (out.soundChannels <= 0 && aud.channels > 0) {
                    out.soundChannels = aud.channels;
                }
                if (aud.capturedChannels > 0) { out.soundCapturedChannels = aud.capturedChannels; }
                if (aud.bitrateKbps > 0) { out.soundBitrateKbps = aud.bitrateKbps; }
                if (!aud.soundStrategy.isEmpty()) { out.soundStrategyActive = aud.soundStrategy; }
                if (aud.recovering) { out.soundRecovering = true; }
                if (aud.soundStrategyLocked) { out.soundStrategyLockedByHost = true; }
            }
            if (st.stream->telemetry.has_value() &&
                !st.stream->telemetry->soundStrategyActive.isEmpty()) {
                out.soundStrategyActive = st.stream->telemetry->soundStrategyActive;
            }
        }
    }
    if (rec != nullptr && ctx.satelliteSupportsMultiStream &&
        !rec->activeMultiStreamAudioRoute.isEmpty()) {
        out.audioRoute = rec->activeMultiStreamAudioRoute;
    }
    const int effCh = out.soundChannels > 0 ? out.soundChannels : 2;
    if (out.soundBitrateKbps <= 0) {
        out.soundBitrateKbps = effCh >= 8 ? 320 : (effCh >= 6 ? 256 : (effCh == 1 ? 80 : 128));
    }
}

void projectSatelliteTelemetry(ActivePlayView& out, const ActivePlayProjectionContext& ctx,
                               const MediaPipelineSupervisor::ActiveStream& act,
                               const source::screen::PictureStats& pic) {
    auto& in = out.telemetryInput;
    in.width = pic.width > 0U ? static_cast<int>(pic.width) : act.videoWidth;
    in.height = pic.height > 0U ? static_cast<int>(pic.height) : act.videoHeight;
    if (pic.fps10x > 0U) {
        in.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
    } else if (act.counters != nullptr) {
        const std::uint64_t shownFps = act.counters->shownPerSecond.load(std::memory_order_relaxed);
        in.fps = shownFps > 0ULL ? static_cast<int>(shownFps) : act.videoFps;
    } else {
        in.fps = act.videoFps;
    }
    in.codec = act.videoCodec.toStdString();
    in.captureStrategy = act.captureStrategy.toStdString();
    if (act.counters != nullptr) {
        const std::uint64_t latUs = act.counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            in.latencyUs = latUs;
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }
        const std::uint64_t rttUs = act.counters->roundTripUs.load(std::memory_order_relaxed);
        if (rttUs != dish::screen::kUnknownUs) { in.roundTripUs = rttUs; }
        in.bitsPerSecond = act.counters->bitsPerSecond.load(std::memory_order_relaxed);
    } else if (pic.width > 0U && pic.delayMs > 0U) {
        in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
    }
    if (act.decoderLink != nullptr) {
        const std::uint16_t dec10 = act.decoderLink->decode10us.load(std::memory_order_relaxed);
        if (dec10 > 0U) { in.decodeUs = static_cast<std::uint64_t>(dec10) * 10ULL; }
    }
    in.hasLossSample = ctx.media != nullptr && ctx.media->hasLossSample();
    in.lossPercent = ctx.media != nullptr ? ctx.media->rollingLossPercent() : 0.0;
    const auto audioOn = dish::screen::effectiveAudioOn(ctx.satelliteSnapshot);
    if (!out.hostSoundSupported) {
        in.audio = dish::screen::TelemetryAudioState::NoSound;
    } else if (out.userLocalSoundMuted ||
               ctx.satelliteSnapshot.audioRoute == dish::screen::AudioRoute::Off) {
        in.audio = dish::screen::TelemetryAudioState::Off;
    } else if (audioOn == dish::screen::PlaceOn::Self) {
        in.audio = dish::screen::TelemetryAudioState::On;
    } else {
        in.audio = dish::screen::TelemetryAudioState::Elsewhere;
    }
}

void projectSatelliteAppMetadata(ActivePlayView& out, const ScreenPcRecord* rec) {
    if (rec == nullptr || !rec->hasScreenState || !rec->lastState.app.has_value()) { return; }
    out.appId = rec->lastState.app->id;
    out.appStarting = rec->lastState.app->state == QLatin1String("starting");
    for (const auto& app : rec->lastState.apps) {
        if (app.id == out.appId) {
            out.appKind = app.kind;
            out.appName = app.name;
            out.appIsDesktop = isDesktopAppDto(app);
            break;
        }
    }
    if (out.appId == QLatin1String("desktop")) {
        out.appKind = QStringLiteral("desktop");
        out.appIsDesktop = true;
    }
}

QString deriveSatelliteDiagnosticKind(const MediaPipelineSupervisor* media,
                                      const MediaPipelineSupervisor::ActiveStream& act) {
    if (act.clock != nullptr) {
        const std::uint64_t nowUs = act.clock->nowUs();
        const std::uint64_t heardUs = act.counters != nullptr
                                          ? act.counters->heardUs.load(std::memory_order_relaxed)
                                          : dish::screen::kUnknownUs;
        if (heardUs == dish::screen::kUnknownUs && nowUs > act.startedUs &&
            (nowUs - act.startedUs) >= 3'000'000ULL) {
            return QStringLiteral("mediaBlocked");
        }
    }
    if (media != nullptr && media->hasLossSample() && media->rollingLossPercent() >= 5.0) {
        return QStringLiteral("congestion");
    }
    if (act.decoder != nullptr &&
        act.decoder->activeBackend() == source::screen::DecoderBackend::Software &&
        act.videoCodec != QLatin1String("h264")) {
        return QStringLiteral("swDecode");
    }
    return {};
}

} // namespace

ActivePlayView projectActivePlayView(const ActivePlayProjectionContext& ctx) {
    ActivePlayView out;
    const bool reconnecting = ctx.power != nullptr && ctx.power->isReconnectingFromSleep();
    const bool satOpen = ctx.media != nullptr && ctx.media->hasActiveVideo();
    out.open = satOpen || ctx.moonlight.open || reconnecting;
    if (!out.open) { return out; }

    if (ctx.settings != nullptr) {
        out.soundOutputName = ctx.settings->probedAudioOutputName();
        out.soundMaxChannels = ctx.settings->probedAudioOutputChannels();
        out.reconfigureStatus = ctx.settings->reconfigureStatus();
        out.reconfigureNoticeKind = ctx.settings->reconfigureNoticeKind();
    }
    if (ctx.input != nullptr) { out.inputMode = ctx.input->playInputMode(); }

    const source::screen::PictureStats pic =
        ctx.media != nullptr ? ctx.media->frameExchange()->stats() : source::screen::PictureStats{};

    if (reconnecting) {
        out.reconnecting = true;
        out.isMoonlight = ctx.power->sleepResumeWasMoonlight();
        out.connectionId = ctx.power->sleepResumeConnId();
        out.pcName = ctx.sleepResumePcName;
        out.appId = ctx.power->sleepResumeAppId();
        out.telemetryInput.width = static_cast<int>(pic.width);
        out.telemetryInput.height = static_cast<int>(pic.height);
        out.telemetryInput.fps = pic.fps10x > 0U ? static_cast<int>((pic.fps10x + 5U) / 10U) : 0;
        out.telemetryInput.audio = dish::screen::TelemetryAudioState::Off;
        return out;
    }

    if (ctx.moonlight.open) {
        projectMoonlightPlay(out, ctx, pic);
        return out;
    }

    const auto* act = ctx.media != nullptr ? ctx.media->activeStream() : nullptr;
    if (act == nullptr || !act->hasVideo) { return out; }

    out.isSatellite = true;
    out.connectionId = act->connectionId;
    out.pcName = ctx.satellitePcName;
    const ScreenPcRecord* rec = ctx.satelliteRecord;
    const auto& snap = ctx.satelliteSnapshot;
    projectSatelliteAppMetadata(out, rec);

    out.hasFirstFrame = ctx.media->frameExchange()->frameCount() > 0ULL;
    out.viewerStalled =
        ctx.media->viewerStalled() || snap.connection == dish::screen::PcConnectionIssue::Faltering;
    out.cannotCapture = ctx.media->cannotCapture();
    out.closingApp = rec != nullptr && rec->closingAppId.has_value() && !out.appId.isEmpty() &&
                     *rec->closingAppId == out.appId;
    out.appStillRunning = rec != nullptr && rec->stillRunningAppId.has_value();
    out.stillRunningAppId = out.appStillRunning ? *rec->stillRunningAppId : QString();
    out.stillRunningAppName =
        out.appStillRunning
            ? (!rec->stillRunningAppName.isEmpty() ? rec->stillRunningAppName : out.appName)
            : QString();
    out.stillRunningTransient =
        out.appStillRunning ||
        (rec != nullptr && dish::screen::isTransientActive(rec->stillRunningUntilMs, ctx.nowMs));
    out.soundFailedTransient =
        rec != nullptr && dish::screen::isTransientActive(rec->soundFailedUntilMs, ctx.nowMs);
    out.soundOffTransient =
        rec != nullptr && dish::screen::isTransientActive(rec->soundOffUntilMs, ctx.nowMs);
    out.mutedLocally = (rec != nullptr && rec->mutedLocally) || ctx.media->userLocalSoundMuted();
    out.userLocalSoundMuted = ctx.media->userLocalSoundMuted();
    out.hostSoundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    out.pillSoundAction =
        dish::screen::playPillSoundActionFor(snap, rec != nullptr && rec->mutedLocally);

    projectSatelliteAudioFields(out, ctx, *act, rec);

    out.hdrActive = act->videoHdr10 || (act->counters != nullptr &&
                                        act->counters->hdr10Active.load(std::memory_order_relaxed));
    const dish::screen::DisplayProbeSnapshot dprobe = ctx.settings != nullptr
                                                          ? ctx.settings->currentDisplayProbe()
                                                          : dish::screen::DisplayProbeSnapshot{};
    out.hdrMaxLuminanceNits = dprobe.maxLuminanceNits > 0 ? dprobe.maxLuminanceNits : 1000;
    out.codec = act->videoCodec;
    out.captureStrategy = act->captureStrategy;
    out.cursorSeparate = rec != nullptr && rec->hasScreenState && rec->lastState.cursorSeparate;
    out.supportsMultiStream = ctx.satelliteSupportsMultiStream;
    out.activeMultiStreamId = rec != nullptr ? rec->activeMultiStreamId : QString();
    out.viewerCount =
        rec != nullptr ? std::max(rec->activeViewerCount, static_cast<int>(rec->roster.size())) : 1;
    out.isAdmin = rec != nullptr && rec->isAdmin;
    out.panicMuteGuests = rec != nullptr && rec->panicMuteGuests;
    out.diagnosticKind = deriveSatelliteDiagnosticKind(ctx.media, *act);

    projectSatelliteTelemetry(out, ctx, *act, pic);
    return out;
}

} // namespace dish::composer
