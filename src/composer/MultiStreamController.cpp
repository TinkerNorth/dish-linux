// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MultiStreamController.h"

#include "composer/PlayStateProjector.h"
#include "source/screen/ScreenControlGateway.h"

#include <QLocale>
#include <QSet>

#include <algorithm>
#include <utility>

namespace dish::composer {

namespace {

constexpr int kHousekeepingIdleIntervalMs = 1'000;
constexpr int kHousekeepingActiveIntervalMs = 250;

QString uiAcceptLanguage() {
    const QString bcp47 = QLocale().bcp47Name();
    return bcp47.isEmpty() ? QStringLiteral("en") : bcp47;
}

} // namespace

struct MultiStreamController::OwnedBundle {
    source::screen::ScreenControlGateway transport;
    arch::Observable<ActivePlayTarget> activePlayTarget{ActivePlayTarget{}};
    ScreenSessionRegistry registry;
    CastSessionCoordinator cast;
    PowerLifecycleBridge power;
    MediaPipelineSupervisor media;
    MoonlightPlayCoordinator moonlightPlay;
    AudioVideoSettingsController settings;
    AppLibraryCoordinator library;
    InputOwnershipCoordinator input;
    StreamLifecycleReconciler reconciler;
    ScreenSessionCommandExecutor executor;

    OwnedBundle(net::WifiConnectionManager* wifi, source::PriorityRequester* priority,
                source::moon::MoonlightManager* moonlight,
                source::StreamQuickSettingsStore* quickSettings,
                input::GamepadInputProcessor* processor, source::nav::GamepadNavBridge* gamepadNav)
        : transport(wifi, nullptr), registry(&transport, nullptr, nullptr, &activePlayTarget),
          cast(&transport, &registry, nullptr), power(&transport, moonlight, {}, nullptr, nullptr),
          media(wifi, priority, {}, nullptr),
          moonlightPlay(moonlight, priority, media.frameExchange(), &media.videoCapabilities(),
                        nullptr),
          settings(wifi, quickSettings, &media.videoCapabilities(), nullptr),
          library(&transport, moonlight, nullptr, nullptr, nullptr),
          input(wifi, moonlight, media.frameExchange(), processor, gamepadNav, nullptr,
                &activePlayTarget),
          reconciler(wifi, &transport, &registry, &media, &settings, &moonlightPlay, &input,
                     nullptr),
          executor(wifi, &transport, &registry, &cast, &moonlightPlay, &media, &settings, &input,
                   &power, &reconciler, nullptr) {}
};

MultiStreamController::MultiStreamController(Dependencies deps, QObject* parent)
    : QObject(parent), wifi_(deps.wifi), transport_(deps.transport), moonlight_(deps.moonlight),
      registry_(deps.registry), cast_(deps.cast), moonlightPlay_(deps.moonlightPlay),
      media_(deps.media), settings_(deps.settings), library_(deps.library), input_(deps.input),
      power_(deps.power), reconciler_(deps.reconciler), executor_(deps.executor),
      activePlayTarget_(deps.activePlayTarget), hooks_(std::move(deps.hooks)) {
    init();
}

MultiStreamController::MultiStreamController(net::WifiConnectionManager* wifi,
                                             source::PriorityRequester* priority, HostHooks hooks,
                                             QObject* parent,
                                             source::moon::MoonlightManager* moonlight,
                                             source::StreamQuickSettingsStore* quickSettings,
                                             input::GamepadInputProcessor* processor,
                                             source::nav::GamepadNavBridge* gamepadNav)
    : QObject(parent), owned_(std::make_unique<OwnedBundle>(wifi, priority, moonlight,
                                                            quickSettings, processor, gamepadNav)),
      wifi_(wifi), transport_(&owned_->transport), moonlight_(moonlight),
      registry_(&owned_->registry), cast_(&owned_->cast), moonlightPlay_(&owned_->moonlightPlay),
      media_(&owned_->media), settings_(&owned_->settings), library_(&owned_->library),
      input_(&owned_->input), power_(&owned_->power), reconciler_(&owned_->reconciler),
      executor_(&owned_->executor), activePlayTarget_(&owned_->activePlayTarget),
      hooks_(std::move(hooks)) {
    init();
}

MultiStreamController::~MultiStreamController() {
    housekeepingTimer_.stop();
    shutdown();
    if (moonlightPlay_ != nullptr) { moonlightPlay_->stopPlay(/*clearExchange=*/false); }
    if (executor_ != nullptr) { executor_->clearCallbacks(); }
    if (reconciler_ != nullptr) { reconciler_->clearCallbacks(); }
    if (media_ != nullptr) {
        if (owned_ != nullptr) { media_->stopActiveStream(true); }
        media_->clearCallbacks();
    }
    if (power_ != nullptr) { power_->clearCallbacks(); }
}

void MultiStreamController::init() {
    bindCollaboratorCallbacks();
    connectSignals();
    syncActivePlayTarget();
    housekeepingTimer_.setInterval(kHousekeepingIdleIntervalMs);
    QObject::connect(&housekeepingTimer_, &QTimer::timeout, this,
                     &MultiStreamController::onHousekeepingTick);
    housekeepingTimer_.start();
}

void MultiStreamController::bindCollaboratorCallbacks() {
    if (power_ != nullptr) {
        power_->setCallbacks(PowerLifecycleBridge::Callbacks{
            [this]() {
                PowerLifecycleBridge::ActivePlaybackSnapshot s;
                if (isMoonlightPlayOpen()) {
                    s.isMoonlight = true;
                    s.hasVideo = true;
                    s.hasAudio = true;
                    s.connectionId = moonlightPlay_->activeHostUuid();
                    s.appId = moonlightPlay_->activeAppId();
                } else if (const auto* act = media_->activeStream(); act != nullptr) {
                    s.isSatellite = true;
                    s.hasVideo = act->hasVideo;
                    s.hasAudio = act->hasAudio;
                    s.connectionId = act->connectionId;
                    s.appId = currentPlayAppId();
                    s.speaksV8 = supportsMultiStream(act->connectionId);
                    if (const ScreenPcRecord* rec = registry_->find(act->connectionId)) {
                        s.activeMultiStreamId = rec->activeMultiStreamId;
                    }
                }
                return s;
            },
            [this](bool clearExchange) { stopAllLocalPlayback(clearExchange); },
            [this](const QString& connId, const QString& appId) { playApp(connId, appId); },
            [this](const QString& uuid, const QString& appId) { playMoonlightApp(uuid, appId); },
            []() { return uiAcceptLanguage(); },
            {},
            {},
        });
    }
    if (media_ != nullptr) {
        media_->setCallbacks(MediaPipelineSupervisor::Callbacks{
            [this](const QString& id) { return pcDisplayName(id); },
            [this]() { return playSurfaceOpen(); },
            hooks_.raiseWindow,
        });
    }
    if (reconciler_ != nullptr) {
        reconciler_->setCallbacks(StreamLifecycleReconciler::Callbacks{
            [this](const QString& id, const dish::screen::SparseScreenWrite& w, bool soundOnly) {
                executor_->sendSparseWrite(id, w, soundOnly);
            },
            [this]() {
                syncActivePlayTarget();
                updateHousekeepingCadence();
            },
            [this]() { activeStreamAppId_.clear(); },
            [this](const QString& id) { return pcDisplayName(id); },
            []() { return uiAcceptLanguage(); },
        });
    }
    if (executor_ != nullptr) {
        executor_->setCallbacks(ScreenSessionCommandExecutor::Callbacks{
            hooks_.bindUnboundPads,
            [this]() { return currentPlayAppId(); },
            [this](const QString& appId) { activeStreamAppId_ = appId; },
            [this](const QString& id) { return pcDisplayName(id); },
            [this]() {
                syncActivePlayTarget();
                updateHousekeepingCadence();
            },
            []() { return uiAcceptLanguage(); },
        });
    }
}

void MultiStreamController::connectSignals() {
    using C = MultiStreamController;
    using M = MediaPipelineSupervisor;
    using R = ScreenSessionRegistry;
    using E = ScreenSessionCommandExecutor;
    using S = AudioVideoSettingsController;
    using P = PowerLifecycleBridge;

    connect(media_, &M::firstFrameReceived, this, &C::stateChanged);
    connect(media_, &M::statsChanged, this, &C::statsChanged);
    connect(media_, &M::healthStateChanged, this, &C::stateChanged);
    connect(media_, &M::streamEndedOnWire, reconciler_,
            &StreamLifecycleReconciler::handleStreamEndedOnWire);
    connect(media_, &M::streamStallFetchNeeded, this,
            [this](const QString& id) { registry_->fetchScreenState(id, uiAcceptLanguage()); });
    connect(media_, &M::audioDeviceLost, reconciler_,
            &StreamLifecycleReconciler::handleAudioDeviceLost);
    connect(media_, &M::fatalVideoDecoderFailure, reconciler_,
            &StreamLifecycleReconciler::handleFatalVideoDecoderFailure);
    connect(media_, &M::mprisPlayRequested, this,
            [this](const QString& id) { setSoundRoute(id, QStringLiteral("self")); });
    connect(media_, &M::mprisPauseRequested, this, [this](const QString& id) {
        executor_->sendSparseWrite(
            id,
            dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound,
                                         buildSnapshot(id)),
            false);
    });

    connect(reconciler_, &StreamLifecycleReconciler::stateChanged, this, &C::stateChanged);
    connect(reconciler_, &StreamLifecycleReconciler::adminStoppedStream, this,
            &C::adminStoppedStream);

    connect(executor_, &E::stateChanged, this, &C::stateChanged);
    connect(executor_, &E::statsChanged, this, &C::statsChanged);
    connect(executor_, &E::raisePlayWindowRequested, this, &C::raisePlayWindowRequested);
    connect(executor_, &E::bindingsMade, this, &C::bindingsMade);
    connect(executor_, &E::multiStreamErrorOccurred, this, &C::multiStreamErrorOccurred);

    connect(settings_, &S::displayCapabilitiesChanged, this, [this] {
        Q_EMIT displayCapabilitiesChanged();
        Q_EMIT stateChanged();
    });
    connect(settings_, &S::streamSettingsChanged, this, [this] {
        Q_EMIT streamSettingsChanged();
        Q_EMIT stateChanged();
    });
    connect(settings_, &S::liveSettingsChanged, executor_, &E::applyLiveSettingsChange);

    connect(library_, &AppLibraryCoordinator::libraryChanged, this, &C::stateChanged);
    connect(library_, &AppLibraryCoordinator::appArtReady, this, &C::appArtReady);
    connect(input_, &InputOwnershipCoordinator::inputModeChanged, this, &C::stateChanged);
    connect(power_, &P::stateChanged, this, &C::stateChanged);
    connect(power_, &P::hostSleepCompleted, this, &C::hostSleepCompleted);
    connect(power_, &P::wakeTimedOut, this, &C::wakeTimedOut);
    connect(cast_, &CastSessionCoordinator::stateChanged, this, &C::stateChanged);

    connect(registry_, &R::stateChanged, this, &C::stateChanged);
    connect(registry_, &R::streamReconcileRequested, this,
            [this](const QString& connId, const models::ScreenStateDto& state) {
                reconciler_->reconcileStream(connId, state);
                if (media_->activeStream() != nullptr &&
                    media_->activeStream()->connectionId == connId) {
                    media_->updateActiveStreamMetadata(connId, state);
                    media_->publishTelemetrySnapshot();
                }
                media_->updateMprisState();
                media_->updateSoundAloneTrayState();
                media_->updatePictureWakeHold();
                updateHousekeepingCadence();
            });
    const auto stopIfActive = [this](const QString& connId) {
        if (media_->activeStream() != nullptr && media_->activeStream()->connectionId == connId) {
            media_->stopActiveStream(true);
            activeStreamAppId_.clear();
            settings_->clearLiveSessionOverride();
            syncActivePlayTarget();
            updateHousekeepingCadence();
        }
    };
    connect(registry_, &R::screenGrantRevoked, this, stopIfActive);
    connect(registry_, &R::pcDisconnected, this,
            [stopIfActive](const QString& connId, bool) { stopIfActive(connId); });
    connect(registry_, &R::pcRemoved, this, [this](const QString& id) {
        library_->purgeConnection(id);
        settings_->removePc(id);
        power_->removePc(id);
    });
    connect(registry_, &R::pendingPlayReady, this, &C::playApp);
    connect(registry_, &R::pcBecameLive, this, [this](const QString& id) {
        if (power_->onPcBecameLive(id)) { Q_EMIT stateChanged(); }
    });
    connect(registry_, &R::adminStoppedStream, this, &C::adminStoppedStream);
    connect(registry_, &R::soundEndedNotice, this, &C::soundEndedNotice);
    connect(registry_, &R::castTargetUnavailable, this,
            [this](const QString& connId, const QString& targetName) {
                Q_EMIT castTargetUnavailable(targetName);
                cast_->refreshTargets(connId);
            });
    connect(registry_, &R::autoInputModeHint, input_,
            &InputOwnershipCoordinator::syncAutoModeFromApp);
    connect(registry_, &R::clearPausedSoundRequested, this, [this](const QString& id) {
        if (media_->pausedSoundConnectionId() == id) { media_->clearPausedSoundConnectionId(); }
    });

    connect(moonlightPlay_, &MoonlightPlayCoordinator::stateChanged, this, [this] {
        syncActivePlayTarget();
        Q_EMIT stateChanged();
    });
    connect(moonlightPlay_, &MoonlightPlayCoordinator::appsChangedForHost, library_,
            &AppLibraryCoordinator::prefetchMoonlightArt);
    connect(moonlightPlay_, &MoonlightPlayCoordinator::reconfigureFinished, this, [this](bool ok) {
        settings_->finishReconfigure(ok ? ReconfigureNoticeKind::None
                                        : ReconfigureNoticeKind::RestartStreamToApply);
    });

    if (transport_ != nullptr) {
        using T = source::screen::IScreenControlTransport;
        connect(transport_, &T::screenEpochChanged, this,
                [this](const QString& id, std::uint32_t e) {
                    registry_->onScreenEpochChanged(id, e, uiAcceptLanguage());
                });
        connect(transport_, &T::screenGrantChanged, this,
                [this](const QString&) { onPoolChanged(); });
        connect(transport_, &T::poolChanged, this, &C::onPoolChanged);
        connect(transport_, &T::connectionIdMigrated, this, &C::onConnectionMigrated);
    }
}

void MultiStreamController::syncActivePlayTarget() {
    if (activePlayTarget_ == nullptr) { return; }
    ActivePlayTarget tgt;
    if (isMoonlightPlayOpen()) {
        tgt.isMoonlight = true;
        tgt.moonlightHostUuid = moonlightPlay_->activeHostUuid();
    }
    if (const auto* act = media_->activeStream(); act != nullptr) {
        tgt.isSatellite = true;
        tgt.satelliteConnId = act->connectionId;
        tgt.satelliteStreamId = act->streamId;
        tgt.satelliteHasVideo = act->hasVideo;
    }
    activePlayTarget_->set(std::move(tgt));
}

void MultiStreamController::stopAllLocalPlayback(bool clearExchange) {
    if (isMoonlightPlayOpen()) {
        input_->resetSessionInputState();
        moonlightPlay_->stopPlay(clearExchange);
    }
    media_->stopActiveStream(clearExchange);
    activeStreamAppId_.clear();
    settings_->clearLiveSessionOverride();
    media_->clearPausedSoundConnectionId();
    media_->setMprisState(source::screen::MprisSoundState::Unregistered);
    media_->updateSoundAloneTrayState();
    media_->updatePictureWakeHold();
    syncActivePlayTarget();
    updateHousekeepingCadence();
}

bool MultiStreamController::shutdown(std::function<void()> onDispatchedDone) {
    if (registry_ != nullptr) { registry_->clearPendingSoundEndNotice(); }
    return power_ != nullptr ? power_->shutdown(std::move(onDispatchedDone)) : false;
}

bool MultiStreamController::playSurfaceOpen() const noexcept {
    return isSatellitePlayOpen() || isMoonlightPlayOpen() || power_->isReconnectingFromSleep();
}

bool MultiStreamController::hasActiveScreenOrSound() const noexcept {
    return playSurfaceOpen() || media_->hasActiveAudio() ||
           !media_->pausedSoundConnectionId().isEmpty();
}

QString MultiStreamController::playSurfaceConnectionId() const {
    if (const auto* act = media_->activeStream(); act != nullptr && act->hasVideo) {
        return act->connectionId;
    }
    if (isMoonlightPlayOpen()) { return moonlightPlay_->activeHostUuid(); }
    if (power_->isReconnectingFromSleep()) { return power_->sleepResumeConnId(); }
    return {};
}

QString MultiStreamController::currentPlayAppId() const {
    if (isMoonlightPlayOpen()) { return moonlightPlay_->activeAppId(); }
    if (const auto* act = media_->activeStream(); act != nullptr) {
        if (const ScreenPcRecord* rec = registry_->find(act->connectionId);
            rec != nullptr && rec->hasScreenState && rec->lastState.app.has_value()) {
            return rec->lastState.app->id;
        }
        return activeStreamAppId_;
    }
    if (power_->isReconnectingFromSleep()) { return power_->sleepResumeAppId(); }
    return {};
}

QString MultiStreamController::pcDisplayName(const QString& connectionId) const {
    if (const QString mlName = moonlightPlay_->hostDisplayName(connectionId); !mlName.isEmpty()) {
        return mlName;
    }
    return registry_->pcDisplayName(connectionId);
}

void MultiStreamController::updateHousekeepingCadence() {
    const int desired = media_->activeStream() != nullptr ? kHousekeepingActiveIntervalMs
                                                          : kHousekeepingIdleIntervalMs;
    if (housekeepingTimer_.interval() != desired) { housekeepingTimer_.setInterval(desired); }
}

void MultiStreamController::onHousekeepingTick() {
    const QString activeVideoConn =
        isSatellitePlayOpen() ? media_->activeStream()->connectionId : QString();
    bool changed = registry_->tickTransientTimeouts(activeVideoConn);
    changed |= settings_->tickReconfigureTimeouts();
    changed |= power_->tickTimeouts();
    media_->tickHealthCheck();
    if (changed) { Q_EMIT stateChanged(); }
}

void MultiStreamController::onPoolChanged() {
    const auto* act = media_->activeStream();
    if (registry_->syncWithPool(act != nullptr ? act->connectionId : QString(),
                                act != nullptr && act->hasVideo, uiAcceptLanguage())) {
        Q_EMIT stateChanged();
    }
}

void MultiStreamController::onConnectionMigrated(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    registry_->migrateConnectionId(oldId, newId);
    media_->migrateConnectionId(oldId, newId);
    library_->migrateConnectionId(oldId, newId);
    settings_->migratePcId(oldId, newId);
    power_->migrateConnectionId(oldId, newId);
    syncActivePlayTarget();
    Q_EMIT stateChanged();
}

void MultiStreamController::applyMultiStreamResponseForTest(
    const QString& connectionId, const models::MultiStreamResponseDto& resp) {
    executor_->applyMultiStreamResponse(connectionId, resp);
}

void MultiStreamController::applyScreenResponseForTest(const QString& connectionId,
                                                       const models::ScreenResponse& resp) {
    const auto* act = media_->activeStream();
    registry_->applyScreenResponse(connectionId, resp, false,
                                   act != nullptr ? act->connectionId : QString(),
                                   act != nullptr && act->hasVideo);
}

void MultiStreamController::refreshMultiStreamState(const QString& connectionId) {
    registry_->refreshMultiStreamState(connectionId, uiAcceptLanguage());
}
void MultiStreamController::joinExistingStream(const QString& connectionId,
                                               const QString& streamOrDisplayId) {
    executor_->joinExistingStream(connectionId, streamOrDisplayId);
}
void MultiStreamController::createVirtualStream(const QString& connectionId, const QString& appId) {
    executor_->createVirtualStream(connectionId, appId);
}
void MultiStreamController::createStreamOnPhysicalDisplay(const QString& connectionId,
                                                          const QString& displayId,
                                                          const QString& appId) {
    executor_->createStreamOnPhysicalDisplay(connectionId, displayId, appId);
}
void MultiStreamController::takeOverStream(const QString& connectionId, const QString& streamId,
                                           const QString& appId) {
    executor_->takeOverStream(connectionId, streamId, appId);
}
void MultiStreamController::leaveMultiStream(const QString& connectionId, bool stopApp) {
    executor_->leaveMultiStream(connectionId, stopApp);
}
void MultiStreamController::setStreamInputPolicy(const QString& connectionId,
                                                 const QString& streamId,
                                                 const QString& targetDeviceId,
                                                 const QString& policy) {
    executor_->setStreamInputPolicy(connectionId, streamId, targetDeviceId, policy);
}
void MultiStreamController::setRosterPanicMute(const QString& connectionId, bool muted) {
    executor_->setRosterPanicMute(connectionId, muted);
}
void MultiStreamController::setCastOverlay(const QString& connectionId, const QString& mode) {
    cast_->setCastOverlay(connectionId, mode);
}
void MultiStreamController::playApp(const QString& id, const QString& appId) {
    executor_->playApp(id, appId);
}
void MultiStreamController::showScreenHere(const QString& id) { executor_->showScreenHere(id); }
void MultiStreamController::showScreenOn(const QString& id, const QString& target) {
    executor_->showScreenOn(id, target);
}
void MultiStreamController::stopScreen(const QString& id) { executor_->stopScreen(id); }
void MultiStreamController::toggleSoundHere(const QString& id) { executor_->toggleSoundHere(id); }
void MultiStreamController::setSoundRoute(const QString& id, const QString& route) {
    executor_->setSoundRoute(id, route);
}
void MultiStreamController::setLocalSoundMuted(const QString& id, bool muted) {
    executor_->setLocalSoundMuted(id, muted);
}
void MultiStreamController::closeApp(const QString& id, const QString& appId, bool force) {
    executor_->closeApp(id, appId, force);
}
void MultiStreamController::forceCloseApp(const QString& id, const QString& appId) {
    executor_->closeApp(id, appId, true);
}
void MultiStreamController::dismissStillRunningBanner(const QString& id) {
    registry_->dismissStillRunningBanner(id);
}
void MultiStreamController::refreshTargets(const QString& id) { cast_->refreshTargets(id); }
void MultiStreamController::leavePlaySurface() { executor_->leavePlaySurface(); }
void MultiStreamController::stopSoundAlone() { executor_->stopSoundAlone(); }
void MultiStreamController::refreshAppLibrary(const QString& id) {
    library_->refreshAppLibrary(id, uiAcceptLanguage());
}
void MultiStreamController::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                             const QString& appName) {
    executor_->playMoonlightApp(hostUuid, appId, appName);
}
void MultiStreamController::lowerBitrateForCongestion() {
    executor_->lowerBitrateForCongestion(playSurfaceConnectionId(), currentPlayAppId(),
                                         playSurfaceOpen());
}
void MultiStreamController::switchCodecToH264() {
    executor_->switchCodecToH264(playSurfaceConnectionId(), currentPlayAppId(), playSurfaceOpen());
}

std::vector<LibraryAppItem>
MultiStreamController::sortedAppsFor(const QString& connectionId) const {
    const ScreenPcRecord* rec = registry_->find(connectionId);
    const models::ScreenStateDto* liveState =
        (rec != nullptr && rec->hasScreenState) ? &rec->lastState : nullptr;
    return library_->sortedAppsFor(
        connectionId, liveState,
        rec != nullptr ? rec->rememberedApps : QList<models::ScreenAppDto>{},
        rec != nullptr ? rec->closingAppId : std::nullopt,
        rec != nullptr ? rec->stillRunningAppId : std::nullopt,
        isMoonlightPlayOpen() ? moonlightPlay_->activeHostUuid() : QString(),
        isMoonlightPlayOpen() ? moonlightPlay_->activeAppId() : QString(),
        [this](const QString& pcId, const QString& appId) {
            return settings_->hasGameStreamOverride(pcId, appId);
        });
}

dish::screen::ScreenSnapshot
MultiStreamController::buildSnapshot(const QString& connectionId) const {
    return buildScreenSnapshot(wifi_, connectionId, registry_->find(connectionId),
                               media_->viewerIdentity().tagHex());
}

reducer::MultiStreamPcState
MultiStreamController::buildMultiStreamPcState(const QString& connectionId) const {
    return dish::composer::buildMultiStreamPcState(
        connectionId, registry_->find(connectionId), buildSnapshot(connectionId),
        supportsMultiStream(connectionId), media_->activeStream());
}

dish::screen::HostPipelineDecision
MultiStreamController::hostPipelineFor(const QString& connectionId) const {
    return buildHostPipelineDecision(wifi_, connectionId, registry_->find(connectionId),
                                     buildSnapshot(connectionId));
}

std::vector<PcRecordView> MultiStreamController::knownPcViews() const {
    std::vector<PcRecordView> out;
    QSet<QString> satelliteIps;
    if (transport_ != nullptr) {
        const auto pcs = transport_->knownPcs();
        out.reserve(pcs.size());
        for (const auto& pc : pcs) {
            if (!pc.address.isEmpty()) { satelliteIps.insert(pc.address); }
            PcRecordView v;
            fillSatellitePcRecordView(v, wifi_, pc.id, pc.name, pc.address, pc.live,
                                      registry_->find(pc.id), media_->viewerIdentity().tagHex(),
                                      media_->activeStream(), power_, registry_->nowMs(),
                                      pc.rememberedScreenGranted, pc.screenGrantedNow);
            out.push_back(std::move(v));
        }
    }
    for (auto& mv : moonlightPlay_->pairedPcViews(satelliteIps, power_)) {
        out.push_back(std::move(mv));
    }
    return out;
}

std::optional<PcRecordView> MultiStreamController::pcViewFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return std::nullopt; }
    for (auto& v : knownPcViews()) {
        if (v.connectionId == connectionId) { return v; }
    }
    PcRecordView fallback;
    fillSatellitePcRecordView(fallback, wifi_, connectionId, connectionId, QString(), false,
                              registry_->find(connectionId), media_->viewerIdentity().tagHex(),
                              media_->activeStream(), power_, registry_->nowMs());
    return fallback;
}

ActivePlayView MultiStreamController::activePlayView() const {
    ActivePlayProjectionContext ctx;
    ctx.wifi = wifi_;
    ctx.media = media_;
    ctx.settings = settings_;
    ctx.input = input_;
    ctx.power = power_;
    ctx.moonlight = moonlightPlay_->projectionInput();
    ctx.nowMs = registry_->nowMs();
    if (power_->isReconnectingFromSleep()) {
        ctx.sleepResumePcName = pcDisplayName(power_->sleepResumeConnId());
    }
    if (const auto* act = media_->activeStream(); act != nullptr && act->hasVideo) {
        ctx.satelliteRecord = registry_->find(act->connectionId);
        ctx.satellitePcName = pcDisplayName(act->connectionId);
        ctx.satelliteSnapshot = buildSnapshot(act->connectionId);
        ctx.satelliteSupportsMultiStream = supportsMultiStream(act->connectionId);
    }
    return projectActivePlayView(ctx);
}

} // namespace dish::composer
