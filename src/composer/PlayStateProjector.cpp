// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PlayStateProjector.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "composer/PowerLifecycleBridge.h"
#include "core/model/Protocol.h"
#include "core/screen/ScreenTransientClock.h"

#include <algorithm>
#include <utility>

namespace dish::composer {

dish::screen::ScreenSnapshot buildScreenSnapshot(const net::WifiConnectionManager* wifi,
                                                 const QString& connectionId,
                                                 const ScreenPcRecord* rec,
                                                 const std::string& viewerTagHex) {
    dish::screen::ScreenSnapshot s;
    const auto* conn = wifi != nullptr ? wifi->get(connectionId) : nullptr;
    if (conn == nullptr) {
        s.connection = dish::screen::PcConnectionIssue::NotConnected;
    } else {
        switch (conn->state()) {
        case net::SessionState::Live:
            s.connection = dish::screen::PcConnectionIssue::Connected;
            break;
        case net::SessionState::Linking:
            s.connection = dish::screen::PcConnectionIssue::Connecting;
            break;
        case net::SessionState::Faltering:
            s.connection = dish::screen::PcConnectionIssue::Faltering;
            break;
        case net::SessionState::Idle:
            s.connection = dish::screen::PcConnectionIssue::NotConnected;
            break;
        case net::SessionState::Stale: {
            const QString fail = conn->sessionFailureToken();
            if (fail == QLatin1String("busy")) {
                s.connection = dish::screen::PcConnectionIssue::Busy;
            } else if (fail == QLatin1String("authRejected")) {
                s.connection = dish::screen::PcConnectionIssue::NeedsPairing;
            } else if (fail == QLatin1String("identityChanged")) {
                s.connection = dish::screen::PcConnectionIssue::IdentityChanged;
            } else if (fail == QLatin1String("versionMismatch")) {
                s.connection = dish::screen::PcConnectionIssue::UpdateSatellite;
            } else {
                s.connection = dish::screen::PcConnectionIssue::ConnectionLost;
            }
            break;
        }
        }
        const auto& caps = conn->lastCapabilities();
        s.capabilitiesKnown = caps.has_value();
        if (caps.has_value()) {
            s.hostScreenPresent = caps->hasHostScreen;
            s.hostScreenSupported = caps->hasHostScreen && caps->hostScreen.supported;
            s.hostSoundKnown = caps->hasHostSound;
            s.hostSoundSupported = !caps->hasHostSound || caps->hostSound.supported;
        }
        const auto grant = conn->screenGrant();
        s.screenGrantAsked = grant.asked;
        s.screenGranted = grant.granted;
        if (grant.denyReason.has_value()) { s.screenDenyReason = grant.denyReason->toStdString(); }
    }

    if (rec != nullptr) {
        s.hasPendingStart = rec->pendingPlayAppId.has_value();
        if (rec->grantWithdrawn) {
            s.screenGranted = false;
            s.screenGrantAsked = true;
        }
        s.localPictureEnd = rec->localPictureEnd;
        if (rec->hasScreenState) {
            const models::ScreenStateDto& st = rec->lastState;
            s.hasState = true;
            s.videoOn = dish::screen::parsePlaceOn(st.video.on.toStdString());
            s.videoCastTarget = st.video.target.toStdString();
            s.videoCastName = st.video.name.toStdString();
            s.videoCastSentBySelf = st.video.sentBy == QLatin1String("self");
            s.audioOn = dish::screen::parsePlaceOn(st.audio.on.toStdString());
            s.audioRoute = dish::screen::parseAudioRoute(st.audio.route.toStdString());
            s.hasCurrentApp = st.app.has_value();
            if (st.app.has_value()) {
                s.currentAppId = st.app->id.toStdString();
                s.currentAppState = st.app->state == QLatin1String("starting")
                                        ? dish::screen::AppRunState::Starting
                                        : dish::screen::AppRunState::Running;
            }
            s.hasStream = st.stream.has_value();
            if (st.stream.has_value()) {
                s.streamId = st.stream->id;
                s.streamBelongsToThisViewer =
                    st.stream->viewerTag == QString::fromStdString(viewerTagHex);
                s.streamHasVideo = st.stream->video.has_value();
                s.streamHasAudio = st.stream->audio.has_value();
            }
            if (st.ended.has_value()) {
                s.hasEnded = true;
                s.endedWhat = dish::screen::parseEndedWhat(st.ended->what.toStdString());
                s.endedReason = st.ended->reason.toStdString();
            }
        }
    }
    return s;
}

reducer::MultiStreamPcState
buildMultiStreamPcState(const QString& connectionId, const ScreenPcRecord* rec,
                        const dish::screen::ScreenSnapshot& snap, bool speaksV8,
                        const MediaPipelineSupervisor::ActiveStream* activeStream) {
    reducer::MultiStreamPcState st;
    st.speaksV8 = speaksV8;
    st.screenGranted = snap.screenGranted;
    if (rec == nullptr) { return st; }

    st.callerRole = reducer::parseCallerRole(rec->callerRole.toStdString());
    if (rec->isAdmin) { st.callerRole = reducer::CallerRole::Admin; }
    st.otherActiveVideoStreams =
        static_cast<std::uint32_t>(std::max(0, rec->otherActiveVideoStreams));
    st.activeViewerCount = static_cast<std::uint32_t>(std::max(0, rec->activeViewerCount));
    st.canCreateVirtualDisplay = rec->canCreateVirtualDisplay || rec->virtualDisplayAvailable;
    st.hasUnusedPhysicalDisplay = rec->hasUnusedPhysicalDisplay;
    st.canStartSeparateScreen =
        rec->canStartSeparateScreen || st.canCreateVirtualDisplay || st.hasUnusedPhysicalDisplay;
    st.separateScreenReason =
        reducer::parseSeparateScreenReason(rec->separateScreenReason.toStdString());
    st.virtualDisplayUnavailableReason =
        reducer::parseSeparateScreenReason(rec->virtualDisplayUnavailableReason.toStdString());
    st.panicMutedGuests = rec->panicMuteGuests;
    st.maxVirtualDisplays = static_cast<std::uint32_t>(std::max(0, rec->maxVirtualDisplays));
    st.activeVirtualDisplays = static_cast<std::uint32_t>(std::max(0, rec->activeVirtualDisplays));
    st.vdd.id = rec->vdd.id.toStdString();
    st.vdd.installed = rec->vdd.installed;
    st.vdd.version = rec->vdd.version.toStdString();
    st.vdd.bundledVersion = rec->vdd.bundledVersion.toStdString();
    st.vdd.versionState =
        reducer::parseVirtualDisplayVersionState(rec->vdd.versionState.toStdString());
    st.vdd.maxDisplays = rec->vdd.maxDisplays;

    for (const auto& d : rec->displays) {
        reducer::DisplayInventoryEntry de;
        de.id = d.id.toStdString();
        de.label = d.label.toStdString();
        de.kind = d.kind.toStdString();
        de.width = d.width;
        de.height = d.height;
        de.refreshHz = d.refreshHz;
        de.primary = d.primary;
        de.attachCount = d.attachCount;
        st.displays.push_back(std::move(de));
    }
    for (const auto& s : rec->sessions) {
        reducer::DisplaySessionSummary ds;
        ds.displayId = s.displayId.toStdString();
        ds.displayLabel = s.displayLabel.toStdString();
        ds.displayKind = s.displayKind.toStdString();
        ds.activeAppId = s.appId.toStdString();
        ds.activeAppName = s.appName.toStdString();
        ds.activeAppState = s.appState.toStdString();
        ds.viewerCount = static_cast<std::uint32_t>(std::max(0, s.viewerCount));
        ds.joinable = s.joinable;
        ds.isOwn = s.isOwn;
        ds.hasAudio = s.hasAudio;
        ds.includesCast = s.includesCast;
        ds.castTargetName = s.castTargetName.toStdString();
        st.sessions.push_back(std::move(ds));
    }

    const bool activeHere = activeStream != nullptr && activeStream->connectionId == connectionId;
    if (!rec->activeMultiStreamId.isEmpty() || activeHere) {
        reducer::ActiveV8Stream own;
        own.streamId = rec->activeMultiStreamId.toStdString();
        own.mediaStreamId = activeHere ? activeStream->streamId : 0U;
        own.displayId = rec->activeMultiStreamDisplayId.toStdString();
        own.hasVideo = activeHere ? activeStream->hasVideo : rec->activeMultiStreamHasVideo;
        own.hasAudio = activeHere ? activeStream->hasAudio : rec->activeMultiStreamHasAudio;
        own.createdAtMs = rec->activeMultiStreamCreatedAtMs;
        st.ownStream = std::move(own);
    }

    const auto videoPlace = dish::screen::effectiveVideoOn(snap);
    st.legacyVideoOnOther = (videoPlace == dish::screen::PlaceOn::Other);
    st.legacyVideoOnSelf = (videoPlace == dish::screen::PlaceOn::Self);
    st.castingActive = (videoPlace == dish::screen::PlaceOn::Cast);
    st.castTargetName = snap.videoCastName;
    const bool otherViewer = reducer::hasOtherActiveViewer(st);
    if (activeHere && activeStream->hasVideo) {
        st.phase = reducer::MultiStreamPhase::LiveHere;
    } else if (activeHere && activeStream->hasAudio) {
        st.phase = reducer::MultiStreamPhase::SoundAlone;
    } else if (videoPlace == dish::screen::PlaceOn::Cast) {
        st.phase = reducer::MultiStreamPhase::Casting;
    } else if (otherViewer) {
        st.phase = reducer::MultiStreamPhase::LiveElsewhere;
    } else if (snap.hasPendingStart) {
        st.phase = reducer::MultiStreamPhase::PendingStart;
    } else {
        st.phase = reducer::MultiStreamPhase::Idle;
    }
    return st;
}

dish::screen::HostPipelineDecision
buildHostPipelineDecision(const net::WifiConnectionManager* wifi, const QString& connectionId,
                          const ScreenPcRecord* rec, const dish::screen::ScreenSnapshot& snap) {
    dish::screen::HostPipelineInput pipeIn;
    pipeIn.capsHostSoundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    if (wifi != nullptr) {
        if (const auto* conn = wifi->get(connectionId); conn != nullptr) {
            if (const auto& optCaps = conn->lastCapabilities(); optCaps.has_value()) {
                const auto& scr = optCaps->hostScreenDetail;
                const auto& snd = optCaps->hostSoundDetail;
                pipeIn.capsDisplayStrategyActive = scr.strategyActive.toStdString();
                pipeIn.capsDisplayStrategyConfigured = scr.strategyConfigured.toStdString();
                pipeIn.capsHdrMode = scr.hdrMode.toStdString();
                pipeIn.capsHdr10Supported = scr.hdr10Supported;
                pipeIn.capsHdrActive = scr.hdrActive;
                pipeIn.capsSoundStrategyActive = snd.strategyActive.toStdString();
                pipeIn.capsSoundStrategyConfigured = snd.strategyConfigured.toStdString();
                pipeIn.capsSoftwareEncoder = scr.softwareEncoder;
                pipeIn.hasHostMetadata = scr.hasStrategyMetadata || snd.hasStrategyMetadata;
            }
        }
    }
    if (rec != nullptr && rec->hasScreenState && rec->lastState.stream.has_value()) {
        const auto& stream = *rec->lastState.stream;
        if (stream.video.has_value()) {
            pipeIn.streamDisplayMode = stream.video->displayMode.toStdString();
            pipeIn.streamHdr = stream.video->hdr.toStdString();
        }
        if (stream.audio.has_value()) {
            pipeIn.streamSoundStrategy = stream.audio->soundStrategy.toStdString();
        }
        if (stream.telemetry.has_value()) {
            const auto& t = *stream.telemetry;
            if (!t.displayMode.isEmpty()) {
                pipeIn.streamDisplayMode = t.displayMode.toStdString();
            }
            if (!t.strategyActive.isEmpty()) {
                pipeIn.streamStrategyActive = t.strategyActive.toStdString();
            }
            if (!t.hdr.isEmpty()) { pipeIn.streamHdr = t.hdr.toStdString(); }
            if (!t.soundStrategyActive.isEmpty()) {
                pipeIn.streamSoundStrategy = t.soundStrategyActive.toStdString();
            }
            if (t.hasSoftwareEncoder) { pipeIn.streamSoftwareEncoder = t.softwareEncoder; }
        }
    }
    return dish::screen::deriveHostPipeline(pipeIn);
}

void fillSatellitePcRecordView(PcRecordView& v, const net::WifiConnectionManager* wifi,
                               const QString& id, const QString& name, const QString& address,
                               bool live, const ScreenPcRecord* rec,
                               const std::string& viewerTagHex,
                               const MediaPipelineSupervisor::ActiveStream* activeStream,
                               const PowerLifecycleBridge* power, std::int64_t nowMs,
                               bool transportRememberedGranted, bool transportGrantedNow) {
    v.connectionId = id;
    v.name = name;
    v.address = address;
    v.live = live;
    v.isMoonlight = false;
    const auto* conn = wifi != nullptr ? wifi->get(id) : nullptr;
    const auto remembered = wifi != nullptr ? wifi->rememberedScreenGrant(id) : std::nullopt;
    const bool speaksV8 = conn != nullptr && proto::settledSpeaksV8(conn->settledProtocolVersion());
    v.screenGrantedNow = transportGrantedNow || (conn != nullptr && conn->screenGrant().granted);
    v.grantedThisRun = rec != nullptr && rec->grantedThisRun;
    v.rememberedGranted =
        transportRememberedGranted || (remembered.has_value() && remembered->granted);
    v.snapshot = buildScreenSnapshot(wifi, id, rec, viewerTagHex);
    v.playStatus = dish::screen::playStatusFor(v.snapshot, /*isDesktop=*/true);
    v.playActions = dish::screen::playCardActionsFor(v.snapshot, /*isDesktop=*/true);
    v.grantVerdict = dish::screen::screenGrantVerdictFor(v.snapshot);
    v.supportsMultiStream = speaksV8;
    v.msState = buildMultiStreamPcState(id, rec, v.snapshot, speaksV8, activeStream);
    v.cta = reducer::derivePlayCta(v.msState, /*isMoonlight=*/false);
    v.canWake = !live && power != nullptr && power->canWakePc(id);
    v.waking = power != nullptr && power->isWakingPc(id);
    v.wakeStillWaiting = power != nullptr && power->isStillWaitingPc(id);
    v.wakeTimedOut = power != nullptr && power->isWakeTimedOutPc(id);

    if (rec != nullptr) {
        v.hasScreenState = rec->hasScreenState;
        v.lastState = rec->lastState;
        v.rememberedApps = rec->rememberedApps;
        v.closingAppId = rec->closingAppId;
        v.stillRunningAppId = rec->stillRunningAppId;
        v.stillRunningAppName = rec->stillRunningAppName;
        v.stillRunningTransient = rec->stillRunningAppId.has_value() ||
                                  dish::screen::isTransientActive(rec->stillRunningUntilMs, nowMs);
        v.soundFailedTransient = dish::screen::isTransientActive(rec->soundFailedUntilMs, nowMs);
        v.soundOffTransient = dish::screen::isTransientActive(rec->soundOffUntilMs, nowMs);
        v.mutedLocally = rec->mutedLocally;
        v.castTargets = rec->castTargets;
        v.hasCastTargets = rec->hasCastTargets;
        v.scanningTargets = rec->scanningTargets;
        v.castOverlayMode =
            rec->castOverlayMode.isEmpty() ? QStringLiteral("intro") : rec->castOverlayMode;
        v.displays = rec->displays;
        v.vdd = rec->vdd;
        v.multiStreams = rec->multiStreams;
        v.sessions = rec->sessions;
        v.roster = rec->roster;
        v.activeMultiStreamId = rec->activeMultiStreamId;
        v.isAdmin = rec->isAdmin;
        v.panicMuteGuests = rec->panicMuteGuests;
        v.maxVirtualDisplays = rec->maxVirtualDisplays;
        v.activeVirtualDisplays = rec->activeVirtualDisplays;
        v.activeViewerCount =
            std::max(rec->activeViewerCount, static_cast<int>(rec->roster.size()));
        v.canJoinActiveStream = rec->canJoinActiveStream;
        v.canStartSeparateScreen = v.msState.canStartSeparateScreen;
        v.canCreateVirtualDisplay = v.msState.canCreateVirtualDisplay;
        v.hasUnusedPhysicalDisplay = v.msState.hasUnusedPhysicalDisplay;
        v.separateScreenReason = rec->separateScreenReason;
        v.virtualDisplayUnavailableReason = rec->virtualDisplayUnavailableReason;
        v.hasOtherViewer = reducer::hasOtherActiveViewer(v.msState);
        for (const auto& st : rec->multiStreams) {
            const bool isOwn = st.isOwnStream || (!rec->activeMultiStreamId.isEmpty() &&
                                                  st.streamId == rec->activeMultiStreamId);
            if (!isOwn) {
                v.hasOtherViewer = true;
                break;
            }
        }
    }
}

} // namespace dish::composer
