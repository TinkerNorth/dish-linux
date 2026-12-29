// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MultiStreamController.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/model/Protocol.h"
#include "core/screen/ScreenWire.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/screen/WaylandVideoHints.h"

#include <QLocale>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <utility>

namespace dish::composer {

namespace {

constexpr std::int64_t kClosingTimeoutMs = dish::screen::kCloseAppStillRunningTimeoutMs;
constexpr std::int64_t kTransientPillNoticeMs = dish::screen::kPlayBannerTransientMs;
constexpr std::int64_t kLocalEndingTtlMs = 10LL * 60LL * 1000LL;
constexpr int kHousekeepingIdleIntervalMs = 1'000;
constexpr int kHousekeepingActiveIntervalMs = 250;

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString uiAcceptLanguage() {
    const QString bcp47 = QLocale().bcp47Name();
    return bcp47.isEmpty() ? QStringLiteral("en") : bcp47;
}

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

struct KnownPcEntry {
    QString id;
    QString name;
    QString address;
    bool live = false;
    net::WifiConnection* conn = nullptr;
};

std::vector<KnownPcEntry> collectKnownPcs(net::WifiConnectionManager* wifi) {
    std::vector<KnownPcEntry> out;
    if (wifi == nullptr) { return out; }
    QSet<QString> seen;

    for (const auto& rem : wifi->remembered()) {
        const QString id = rem.id;
        if (id.isEmpty() || seen.contains(id)) { continue; }
        seen.insert(id);
        auto* conn = wifi->get(id);
        KnownPcEntry entry;
        entry.id = id;
        entry.conn = conn;
        if (conn != nullptr) {
            entry.name = conn->server().name.isEmpty() ? rem.name : conn->server().name;
            entry.address = conn->server().ip.isEmpty() ? rem.ip : conn->server().ip;
            entry.live = conn->state() == net::SessionState::Live;
        } else {
            entry.name = rem.name;
            entry.address = rem.ip;
        }
        if (entry.name.isEmpty()) { entry.name = entry.address; }
        out.push_back(std::move(entry));
    }

    const auto& conns = wifi->connections();
    for (auto it = conns.cbegin(); it != conns.cend(); ++it) {
        if (seen.contains(it.key()) || it.value() == nullptr) { continue; }
        seen.insert(it.key());
        auto* conn = it.value();
        KnownPcEntry entry;
        entry.id = it.key();
        entry.conn = conn;
        entry.name = conn->server().name.isEmpty() ? conn->server().ip : conn->server().name;
        entry.address = conn->server().ip;
        entry.live = conn->state() == net::SessionState::Live;
        out.push_back(std::move(entry));
    }
    return out;
}

} // namespace

MultiStreamController::MultiStreamController(net::WifiConnectionManager* wifi,
                                             source::PriorityRequester* priority, HostHooks hooks,
                                             QObject* parent,
                                             source::moon::MoonlightManager* moonlight,
                                             source::StreamQuickSettingsStore* quickSettings,
                                             input::GamepadInputProcessor* processor,
                                             source::nav::GamepadNavBridge* gamepadNav)
    : QObject(parent), wifi_(wifi), priority_(priority), moonlight_(moonlight),
      hooks_(std::move(hooks)),
      power_(
          wifi, moonlight,
          PowerLifecycleBridge::Callbacks{
              [this]() {
                  PowerLifecycleBridge::ActivePlaybackSnapshot s;
                  if (isMoonlightPlayOpen()) {
                      s.isMoonlight = true;
                      s.hasVideo = true;
                      s.hasAudio = true;
                      s.connectionId = activeMoonlightHostUuid_;
                      s.appId = activeMoonlightAppId_;
                  } else if (const auto* act = media_.activeStream(); act != nullptr) {
                      s.isSatellite = true;
                      s.hasVideo = act->hasVideo;
                      s.hasAudio = act->hasAudio;
                      s.connectionId = act->connectionId;
                      s.appId = currentPlayAppId();
                      s.speaksV8 = supportsMultiStream(act->connectionId);
                      if (const auto it = records_.constFind(act->connectionId);
                          it != records_.constEnd()) {
                          s.activeMultiStreamId = it->activeMultiStreamId;
                      }
                  }
                  return s;
              },
              [this](bool clearExchange) {
                  if (isMoonlightPlayOpen()) {
                      activeMoonlightHostUuid_.clear();
                      activeMoonlightAppId_.clear();
                      activeMoonlightAppName_.clear();
                      input_.resetSessionInputState();
                      if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
                      if (clearExchange) { media_.frameExchange()->clear(); }
                  }
                  media_.stopActiveStream(clearExchange);
                  activeStreamAppId_.clear();
                  settings_.clearLiveSessionOverride();
                  media_.clearPausedSoundConnectionId();
                  media_.setMprisState(source::screen::MprisSoundState::Unregistered);
                  media_.updateSoundAloneTrayState();
                  media_.updatePictureWakeHold();
                  updateHousekeepingCadence();
              },
              [this](const QString& connId, const QString& appId) { playApp(connId, appId); },
              [this](const QString& uuid, const QString& appId) { playMoonlightApp(uuid, appId); },
              []() { return uiAcceptLanguage(); },
          },
          this),
      media_(wifi, priority,
             MediaPipelineSupervisor::Callbacks{
                 [this](const QString& id) { return pcDisplayName(id); },
                 [this]() { return playSurfaceOpen(); },
                 hooks_.raiseWindow,
             },
             this),
      settings_(wifi, quickSettings, &media_.videoCapabilities(), this),
      library_(wifi, moonlight, this),
      input_(wifi, moonlight, media_.frameExchange(), processor, gamepadNav, this) {
    input_.setTargetResolver([this]() {
        InputOwnershipCoordinator::ActiveTarget t;
        t.isMoonlight = isMoonlightPlayOpen();
        t.moonlightHostUuid = activeMoonlightHostUuid_;
        if (const auto* act = media_.activeStream(); act != nullptr) {
            t.isSatellite = true;
            t.satelliteConnId = act->connectionId;
        }
        return t;
    });

    QObject::connect(&media_, &MediaPipelineSupervisor::firstFrameReceived, this,
                     &MultiStreamController::stateChanged);
    QObject::connect(&media_, &MediaPipelineSupervisor::statsChanged, this,
                     &MultiStreamController::statsChanged);
    QObject::connect(&media_, &MediaPipelineSupervisor::healthStateChanged, this,
                     &MultiStreamController::stateChanged);
    QObject::connect(&media_, &MediaPipelineSupervisor::streamEndedOnWire, this,
                     &MultiStreamController::handleStreamEndedOnWire);
    QObject::connect(&media_, &MediaPipelineSupervisor::streamStallFetchNeeded, this,
                     &MultiStreamController::fetchScreenState);
    QObject::connect(&media_, &MediaPipelineSupervisor::audioDeviceLost, this,
                     &MultiStreamController::handleAudioDeviceLost);
    QObject::connect(&media_, &MediaPipelineSupervisor::fatalVideoDecoderFailure, this,
                     &MultiStreamController::handleFatalVideoDecoderFailure);
    QObject::connect(&media_, &MediaPipelineSupervisor::mprisPlayRequested, this,
                     [this](const QString& id) { setSoundRoute(id, QStringLiteral("self")); });
    QObject::connect(
        &media_, &MediaPipelineSupervisor::mprisPauseRequested, this, [this](const QString& id) {
            const auto snap = buildSnapshot(id);
            sendSparseWrite(
                id, dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
                /*soundOnlyAct=*/false);
        });

    QObject::connect(&settings_, &AudioVideoSettingsController::displayCapabilitiesChanged, this,
                     [this] {
                         Q_EMIT displayCapabilitiesChanged();
                         Q_EMIT stateChanged();
                     });
    QObject::connect(&settings_, &AudioVideoSettingsController::streamSettingsChanged, this,
                     [this] {
                         Q_EMIT streamSettingsChanged();
                         Q_EMIT stateChanged();
                     });
    QObject::connect(&settings_, &AudioVideoSettingsController::liveSettingsChanged, this,
                     &MultiStreamController::onLiveSettingsChanged);

    QObject::connect(&library_, &AppLibraryCoordinator::libraryChanged, this,
                     &MultiStreamController::stateChanged);
    QObject::connect(&library_, &AppLibraryCoordinator::appArtReady, this,
                     &MultiStreamController::appArtReady);

    QObject::connect(&input_, &InputOwnershipCoordinator::inputModeChanged, this,
                     &MultiStreamController::stateChanged);

    QObject::connect(&power_, &PowerLifecycleBridge::stateChanged, this,
                     &MultiStreamController::stateChanged);
    QObject::connect(&power_, &PowerLifecycleBridge::hostSleepCompleted, this,
                     &MultiStreamController::hostSleepCompleted);

    if (wifi_ != nullptr) {
        QObject::connect(wifi_, &net::WifiConnectionManager::screenEpochChanged, this,
                         &MultiStreamController::onScreenEpochChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenGrantChanged, this,
                         [this](const QString&) { onPoolChanged(); });
        QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this,
                         &MultiStreamController::onPoolChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::connectionIdMigrated, this,
                         &MultiStreamController::onConnectionMigrated);
    }
    if (moonlight_ != nullptr) {
        QObject::connect(moonlight_, &source::moon::MoonlightManager::rowsChanged, this, [this] {
            if (!activeMoonlightHostUuid_.isEmpty() &&
                moonlight_->activePlayHostUuid() != activeMoonlightHostUuid_) {
                activeMoonlightHostUuid_.clear();
                activeMoonlightAppId_.clear();
                activeMoonlightAppName_.clear();
                media_.frameExchange()->clear();
            }
            Q_EMIT stateChanged();
        });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::appsChanged, this,
                         [this](const QString& uuid) {
                             library_.prefetchMoonlightArt(uuid);
                             Q_EMIT stateChanged();
                         });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::playHdrModeChanged, this,
                         [this](const QString& uuid, bool) {
                             if (uuid == activeMoonlightHostUuid_) { Q_EMIT stateChanged(); }
                         });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::playReconfigureFinished, this,
                         [this](const QString& uuid, bool ok) {
                             if (uuid != activeMoonlightHostUuid_) { return; }
                             settings_.finishReconfigure(
                                 ok ? ReconfigureNoticeKind::None
                                    : ReconfigureNoticeKind::RestartStreamToApply);
                             Q_EMIT stateChanged();
                         });
    }

    housekeepingTimer_.setInterval(kHousekeepingIdleIntervalMs);
    QObject::connect(&housekeepingTimer_, &QTimer::timeout, this,
                     &MultiStreamController::onHousekeepingTick);
    housekeepingTimer_.start();
}

MultiStreamController::~MultiStreamController() {
    housekeepingTimer_.stop();
    shutdown();
    // Tear down active media & detach all sibling-to-parent callbacks while
    // every member is still alive so reverse member destruction can never
    // invoke a callback on an already-destroyed sibling (e.g. power_).
    media_.stopActiveStream(true);
    media_.clearCallbacks();
    input_.setTargetResolver({});
    power_.clearCallbacks();
}

bool MultiStreamController::shutdown(std::function<void()> onDispatchedDone) {
    pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    pendingSoundEndAtMs_ = 0;
    return power_.shutdown(std::move(onDispatchedDone));
}

bool MultiStreamController::isMoonlightPlayOpen() const noexcept {
    return !activeMoonlightHostUuid_.isEmpty() && moonlight_ != nullptr &&
           moonlight_->activePlayHostUuid() == activeMoonlightHostUuid_;
}

bool MultiStreamController::playSurfaceOpen() const noexcept {
    return isSatellitePlayOpen() || isMoonlightPlayOpen() || power_.isReconnectingFromSleep();
}

bool MultiStreamController::hasActiveScreenOrSound() const noexcept {
    return playSurfaceOpen() || media_.hasActiveAudio() ||
           !media_.pausedSoundConnectionId().isEmpty();
}

QString MultiStreamController::playSurfaceConnectionId() const {
    if (const auto* act = media_.activeStream(); act != nullptr && act->hasVideo) {
        return act->connectionId;
    }
    if (isMoonlightPlayOpen()) { return activeMoonlightHostUuid_; }
    if (power_.isReconnectingFromSleep()) { return power_.sleepResumeConnId(); }
    return {};
}

QString MultiStreamController::currentPlayAppId() const {
    if (isMoonlightPlayOpen()) { return activeMoonlightAppId_; }
    if (const auto* act = media_.activeStream(); act != nullptr) {
        if (const auto it = records_.constFind(act->connectionId);
            it != records_.constEnd() && it->hasScreenState) {
            if (const auto& app = it->lastState.app; app.has_value()) { return app->id; }
        }
        return activeStreamAppId_;
    }
    if (power_.isReconnectingFromSleep()) { return power_.sleepResumeAppId(); }
    return {};
}

QString MultiStreamController::pcDisplayName(const QString& connectionId) const {
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        if (const auto row = moonlight_->row(connectionId); row.has_value()) { return row->name; }
    }
    if (wifi_ == nullptr) { return connectionId; }
    if (const auto* conn = wifi_->get(connectionId)) {
        if (!conn->server().name.isEmpty()) { return conn->server().name; }
        if (!conn->server().ip.isEmpty()) { return conn->server().ip; }
    }
    for (const auto& rem : wifi_->remembered()) {
        if (rem.id == connectionId) { return rem.name.isEmpty() ? rem.ip : rem.name; }
    }
    return connectionId;
}

QString MultiStreamController::castTvNameFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd() || !it->hasScreenState) { return {}; }
    if (it->lastState.video.on == QLatin1String("cast")) { return it->lastState.video.name; }
    return {};
}

bool MultiStreamController::castSentBySelfFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd() || !it->hasScreenState) { return false; }
    return it->lastState.video.on == QLatin1String("cast") &&
           it->lastState.video.sentBy == QLatin1String("self");
}

QString MultiStreamController::castOverlayModeFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it != records_.constEnd() && !it->castOverlayMode.isEmpty()) { return it->castOverlayMode; }
    return QStringLiteral("intro");
}

bool MultiStreamController::supportsMultiStream(const QString& connectionId) const {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return false; }
    const auto* conn = wifi_->get(connectionId);
    return conn != nullptr && proto::settledSpeaksV8(conn->settledProtocolVersion());
}

void MultiStreamController::updateHousekeepingCadence() {
    const int desired = media_.activeStream() != nullptr ? kHousekeepingActiveIntervalMs
                                                         : kHousekeepingIdleIntervalMs;
    if (housekeepingTimer_.interval() != desired) { housekeepingTimer_.setInterval(desired); }
}

void MultiStreamController::emitSoundEnding(dish::screen::SoundEndNotice notice) {
    if (notice == dish::screen::SoundEndNotice::None) { return; }
    if (!mainWindowVisible_) {
        pendingSoundEndNotice_ = notice;
        pendingSoundEndAtMs_ = steadyNowMs();
        return;
    }
    Q_EMIT soundEndedNotice(notice);
}

void MultiStreamController::onHousekeepingTick() {
    const std::int64_t now = steadyNowMs();
    bool changed = false;
    for (auto it = records_.begin(); it != records_.end(); ++it) {
        auto& record = it.value();
        if (record.closingAppId.has_value() &&
            (now - record.closingStartedMs) >= kClosingTimeoutMs) {
            const QString timedOutId = *record.closingAppId;
            record.closingAppId.reset();
            if (isSatellitePlayOpen() && media_.activeStream()->connectionId == it.key()) {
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
            changed = true;
        }
        if (record.stillRunningUntilMs > 0 && now >= record.stillRunningUntilMs) {
            record.stillRunningUntilMs = 0;
            changed = true;
        }
        if (record.soundFailedUntilMs > 0 && now >= record.soundFailedUntilMs) {
            record.soundFailedUntilMs = 0;
            changed = true;
        }
        if (record.soundOffUntilMs > 0 && now >= record.soundOffUntilMs) {
            record.soundOffUntilMs = 0;
            changed = true;
        }
        if (record.localPictureEnd != dish::screen::PlayEndKind::None &&
            (now - record.localEndingSinceMs) >= kLocalEndingTtlMs) {
            record.localPictureEnd = dish::screen::PlayEndKind::None;
            changed = true;
        }
    }
    if (power_.tickTimeouts()) { changed = true; }
    if (settings_.tickReconfigureTimeouts()) { changed = true; }
    media_.tickHealthCheck();
    if (changed) { Q_EMIT stateChanged(); }
}

void MultiStreamController::onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch) {
    PcRecord& rec = records_[connectionId];
    if (rec.lastRequestedEpoch == std::optional<std::uint32_t>(epoch) && rec.hasScreenState) {
        return;
    }
    rec.lastRequestedEpoch = epoch;
    fetchScreenState(connectionId);
}

void MultiStreamController::onPoolChanged() {
    if (wifi_ == nullptr) { return; }
    bool changed = false;
    const auto knownPcs = collectKnownPcs(wifi_);
    QSet<QString> knownIds;
    knownIds.reserve(static_cast<qsizetype>(knownPcs.size()));
    for (const auto& pc : knownPcs) { knownIds.insert(pc.id); }

    for (const auto& pc : knownPcs) {
        const QString id = pc.id;
        auto* conn = pc.conn;
        const auto remembered = wifi_->rememberedScreenGrant(id);
        const bool everGranted = (remembered.has_value() && remembered->granted) ||
                                 (conn != nullptr && conn->screenGrant().granted);
        if (!everGranted && !records_.contains(id)) { continue; }

        PcRecord& rec = records_[id];
        if (conn != nullptr && conn->screenGrant().granted) {
            if (!rec.grantedThisRun) { changed = true; }
            rec.grantedThisRun = true;
            rec.grantWithdrawn = false;
            if (!rec.hasScreenState && conn->state() == net::SessionState::Live) {
                fetchScreenState(id);
            }
            if (rec.pendingPlayAppId.has_value() && conn->state() == net::SessionState::Live) {
                const QString pendingApp = *rec.pendingPlayAppId;
                rec.pendingPlayAppId.reset();
                playApp(id, pendingApp);
            }
            if (conn->state() == net::SessionState::Live && power_.onPcBecameLive(id)) {
                changed = true;
            }
        } else if (conn != nullptr && conn->screenGrant().asked && !conn->screenGrant().granted) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            rec.activeMultiStreamId.clear();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            if (media_.pausedSoundConnectionId() == id) { media_.clearPausedSoundConnectionId(); }
            if (media_.activeStream() != nullptr && media_.activeStream()->connectionId == id) {
                media_.stopActiveStream(true);
                activeStreamAppId_.clear();
                settings_.clearLiveSessionOverride();
                changed = true;
            }
        } else if (conn == nullptr || conn->state() == net::SessionState::Stale) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            rec.activeMultiStreamId.clear();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            if (media_.pausedSoundConnectionId() == id) { media_.clearPausedSoundConnectionId(); }
            if (media_.activeStream() != nullptr && media_.activeStream()->connectionId == id) {
                const bool hadVideo = media_.activeStream()->hasVideo;
                media_.stopActiveStream(true);
                activeStreamAppId_.clear();
                settings_.clearLiveSessionOverride();
                if (hadVideo) {
                    rec.localPictureEnd = dish::screen::PlayEndKind::ConnectionLost;
                    rec.localEndingSinceMs = steadyNowMs();
                } else {
                    emitSoundEnding(dish::screen::SoundEndNotice::ConnectionLost);
                }
                changed = true;
            }
        }
    }

    if (media_.activeStream() != nullptr &&
        !knownIds.contains(media_.activeStream()->connectionId)) {
        media_.stopActiveStream(true);
        activeStreamAppId_.clear();
        settings_.clearLiveSessionOverride();
        changed = true;
    }
    if (!media_.pausedSoundConnectionId().isEmpty() &&
        !knownIds.contains(media_.pausedSoundConnectionId())) {
        media_.clearPausedSoundConnectionId();
        changed = true;
    }
    for (auto it = records_.begin(); it != records_.end();) {
        if (!knownIds.contains(it.key())) {
            const QString removedId = it.key();
            const bool keptByMoonlight = moonlight_ != nullptr && moonlight_->knows(removedId);
            if (!keptByMoonlight) {
                library_.purgeConnection(removedId);
                settings_.removePc(removedId);
                power_.removePc(removedId);
            }
            it = records_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    media_.updateMprisState();
    media_.updateSoundAloneTrayState();
    media_.updatePictureWakeHold();
    updateHousekeepingCadence();
    if (changed) { Q_EMIT stateChanged(); }
}

void MultiStreamController::onConnectionMigrated(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    if (records_.contains(oldId)) { records_.insert(newId, records_.take(oldId)); }
    media_.migrateConnectionId(oldId, newId);
    library_.migrateConnectionId(oldId, newId);
    settings_.migratePcId(oldId, newId);
    power_.migrateConnectionId(oldId, newId);
    Q_EMIT stateChanged();
}

void MultiStreamController::fetchScreenState(const QString& connectionId) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    const bool sent = wifi_->fetchScreen(
        connectionId, uiAcceptLanguage(), [this, connectionId](const models::ScreenResponse& resp) {
            if (!resp.ok() || !resp.state.has_value()) {
                if (auto it = records_.find(connectionId); it != records_.end()) {
                    it->lastRequestedEpoch.reset();
                }
            }
            applyScreenResponse(connectionId, resp, /*fromSoundOnlyAct=*/false);
        });
    if (!sent) {
        if (auto it = records_.find(connectionId); it != records_.end()) {
            it->lastRequestedEpoch.reset();
        }
    }
}

void MultiStreamController::applyMultiStreamList(const QString& connectionId,
                                                 const models::MultiStreamListResponseDto& ms) {
    PcRecord& rec = records_[connectionId];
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

    // MS-LIN-05: populate activeMultiStreamId when a legacy-started stream is
    // mirrored in multiStream.streams[] on a v8 host so Leave/Quit use DELETE v8.
    if (rec.activeMultiStreamId.isEmpty() && media_.activeStream() != nullptr &&
        media_.activeStream()->connectionId == connectionId) {
        for (const auto& st : ms.streams) {
            if (st.isOwnStream || st.streamIdNum == media_.activeStream()->streamId) {
                rec.activeMultiStreamId = st.streamId;
                rec.activeMultiStreamDisplayId = st.displayId;
                rec.activeMultiStreamHasVideo = st.hasVideo;
                rec.activeMultiStreamHasAudio = st.hasAudio;
                rec.activeMultiStreamAudioRoute = st.audioRoute;
                rec.activeMultiStreamInputPolicy = st.inputPolicy;
                rec.activeMultiStreamCreatedAtMs = steadyNowMs();
                break;
            }
        }
    }
}

void MultiStreamController::applyScreenResponse(const QString& connectionId,
                                                const models::ScreenResponse& resp,
                                                bool fromSoundOnlyAct) {
    PcRecord& rec = records_[connectionId];
    // ERR-WIRE-08 / MS-4: ONLY HTTP 403 with code == "SCREEN_NOT_GRANTED" revokes screen grant!
    if (reducer::shouldRevokeScreenGrant(resp.httpStatus,
                                         resp.code.value_or(QString()).toStdString())) {
        rec.grantWithdrawn = true;
        rec.lastRequestedEpoch.reset();
        rec.activeMultiStreamId.clear();
        if (media_.pausedSoundConnectionId() == connectionId) {
            media_.clearPausedSoundConnectionId();
        }
        if (media_.activeStream() != nullptr &&
            media_.activeStream()->connectionId == connectionId) {
            media_.stopActiveStream(true);
            activeStreamAppId_.clear();
            settings_.clearLiveSessionOverride();
        }
        media_.updateMprisState();
        media_.updateSoundAloneTrayState();
        updateHousekeepingCadence();
        Q_EMIT stateChanged();
        return;
    }
    if (!resp.ok() || !resp.state.has_value()) {
        if (resp.httpStatus >= 400) {
            applyWriteFailure(connectionId, resp.httpStatus, resp.error.value_or(QString()),
                              fromSoundOnlyAct, !fromSoundOnlyAct);
        }
        return;
    }

    const models::ScreenStateDto& state = *resp.state;
    if (rec.hasScreenState && dish::screen::isNewer32(rec.lastState.epoch, state.epoch)) { return; }

    if (!input_.userOverrodeInputMode()) {
        if (state.sessionMode == QLatin1String("desktop")) {
            input_.syncAutoModeFromApp(true);
        } else if (state.sessionMode == QLatin1String("game")) {
            input_.syncAutoModeFromApp(false);
        } else if (state.app.has_value()) {
            input_.syncAutoModeFromApp(state.app->id == QLatin1String("desktop"));
        }
    }

    const QString prevAudioRoute = rec.hasScreenState ? rec.lastState.audio.route : QString();
    rec.lastState = state;
    rec.hasScreenState = true;
    rec.grantWithdrawn = false;
    rec.grantedThisRun = true;
    rec.lastRequestedEpoch = state.epoch;
    if (!state.apps.isEmpty()) { rec.rememberedApps = state.apps; }
    if (state.multiStream.has_value()) { applyMultiStreamList(connectionId, *state.multiStream); }
    if (wifi_ != nullptr) { wifi_->updateClientScreenEpoch(connectionId, state.epoch); }

    const bool pcStoppedEverything =
        !state.app.has_value() ||
        (state.video.on == QLatin1String("none") && state.audio.on == QLatin1String("none"));
    if (state.audio.on == QLatin1String("self") && state.audio.route != QLatin1String("none")) {
        rec.mutedLocally = false;
    }
    if (media_.pausedSoundConnectionId() == connectionId &&
        (pcStoppedEverything || state.video.on == QLatin1String("self") ||
         state.audio.on == QLatin1String("other") || state.audio.on == QLatin1String("self"))) {
        media_.clearPausedSoundConnectionId();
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
        rec.localEndingSinceMs = steadyNowMs();
        if (media_.activeStream() != nullptr &&
            media_.activeStream()->connectionId == connectionId) {
            media_.stopActiveStream(true);
            activeStreamAppId_.clear();
            settings_.clearLiveSessionOverride();
        }
        Q_EMIT adminStoppedStream(connectionId, pcDisplayName(connectionId));
    }

    if (state.ended.has_value() && state.ended->what == QLatin1String("sound") &&
        state.ended->epoch != rec.lastSoundEndingEpoch) {
        rec.lastSoundEndingEpoch = state.ended->epoch;
        if (media_.pausedSoundConnectionId() == connectionId) {
            media_.clearPausedSoundConnectionId();
        }
        emitSoundEnding(dish::screen::soundEndNoticeFor(state.ended->reason.toStdString()));
    }

    const bool openHereNow =
        (media_.activeStream() != nullptr && media_.activeStream()->connectionId == connectionId &&
         media_.activeStream()->hasVideo) ||
        state.video.on == QLatin1String("self");
    if (openHereNow && state.audio.route == QLatin1String("none") &&
        prevAudioRoute != QLatin1String("none")) {
        rec.soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
    }

    if (fromSoundOnlyAct && state.app.has_value() && state.audio.on != QLatin1String("self")) {
        if (openHereNow) {
            rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else {
            emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }

    reconcileStream(connectionId, state);
    if (media_.activeStream() != nullptr && media_.activeStream()->connectionId == connectionId) {
        media_.updateActiveStreamMetadata(connectionId, state);
        media_.publishTelemetrySnapshot();
    }
    media_.updateMprisState();
    media_.updateSoundAloneTrayState();
    media_.updatePictureWakeHold();
    updateHousekeepingCadence();
    Q_EMIT stateChanged();
}

void MultiStreamController::applyWriteFailure(const QString& connectionId, int httpStatus,
                                              const QString& errCode, bool soundOnlyAct,
                                              bool videoAct) {
    PcRecord& rec = records_[connectionId];
    if (httpStatus == 404 && errCode == QLatin1String(proto::kErrUnknownApp)) {
        rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotStart;
        rec.localEndingSinceMs = steadyNowMs();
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
        Q_EMIT castTargetUnavailable(deadName);
        refreshTargets(connectionId);
    } else if (httpStatus == 422 && errCode == QLatin1String(proto::kErrNothingPlayable)) {
        if (soundOnlyAct) {
            if (isSatellitePlayOpen() && media_.activeStream()->connectionId == connectionId) {
                rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
            } else {
                emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
            }
        } else if (videoAct) {
            rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
            rec.localEndingSinceMs = steadyNowMs();
        }
    } else if (soundOnlyAct) {
        if (isSatellitePlayOpen() && media_.activeStream()->connectionId == connectionId) {
            rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else {
            emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }
    Q_EMIT stateChanged();
}

void MultiStreamController::reconcileStream(const QString& connectionId,
                                            const models::ScreenStateDto& state) {
    const auto recIt = records_.find(connectionId);
    const bool activeForThisPc =
        media_.activeStream() != nullptr && media_.activeStream()->connectionId == connectionId;

    // MS-LIN-01 (Law MS-1): when this viewer owns an active v8 stream (from
    // HTTP 201 or mirrored in multiStream.streams[]), reconcile strictly via
    // MultiStreamSessionReducer::reconcileOwnV8Stream with HTTP 201 grace
    // immunity so legacy `video.on == "none"` NEVER tears down a live v8 stream!
    if (recIt != records_.end() && !recIt->activeMultiStreamId.isEmpty()) {
        std::vector<std::string> reportedOwnIds;
        if (state.multiStream.has_value()) {
            for (const auto& st : state.multiStream->streams) {
                if (st.streamId == recIt->activeMultiStreamId) {
                    reportedOwnIds.push_back(st.streamId.toStdString());
                    if (st.audioChannels > 0 && activeForThisPc) {
                        media_.setLiveAudioChannels(static_cast<std::uint8_t>(st.audioChannels));
                    }
                    break;
                }
            }
        }
        reducer::ActiveV8Stream own;
        own.streamId = recIt->activeMultiStreamId.toStdString();
        own.createdAtMs = recIt->activeMultiStreamCreatedAtMs;
        own.hasVideo = recIt->activeMultiStreamHasVideo;
        own.hasAudio = recIt->activeMultiStreamHasAudio;
        const auto action = reducer::reconcileOwnV8Stream(
            own, reportedOwnIds, state.multiStream.has_value(), steadyNowMs());
        if (action == reducer::ViewerReconcileAction::Keep) {
            if (activeForThisPc && state.stream.has_value() &&
                media_.activeStream()->streamId == state.stream->id) {
                bool decFailed = false;
                bool audFailed = false;
                media_.reconcileActiveStreamMedia(connectionId, state, decFailed, audFailed);
            }
            return;
        }
        // Stream genuinely vanished after grace window: tear down cleanly.
        recIt->activeMultiStreamId.clear();
        if (activeForThisPc) {
            media_.stopActiveStream(true);
            activeStreamAppId_.clear();
            settings_.clearLiveSessionOverride();
        }
        return;
    }

    const auto snap = buildSnapshot(connectionId);
    const std::uint32_t currentId = activeForThisPc ? media_.activeStream()->streamId : 0U;

    const dish::screen::ViewerStep step = dish::screen::viewerStepFor(snap, currentId);
    switch (step) {
    case dish::screen::ViewerStep::Idle:
        break;
    case dish::screen::ViewerStep::ReleaseForeignViewer: {
        if (recIt != records_.end() && recIt->writesInFlight > 0U) { break; }
        const auto clearWrite =
            dish::screen::screenWriteFor(dish::screen::PlayAct::ReleaseForeignViewer, snap);
        if (!clearWrite.isEmpty()) { sendSparseWrite(connectionId, clearWrite, false); }
        break;
    }
    case dish::screen::ViewerStep::Stop:
        if (activeForThisPc) {
            media_.stopActiveStream(true);
            activeStreamAppId_.clear();
            settings_.clearLiveSessionOverride();
        }
        break;
    case dish::screen::ViewerStep::StartOrKeep:
        if (activeForThisPc && state.stream.has_value() && currentId == state.stream->id) {
            bool decFailed = false;
            bool audFailed = false;
            media_.reconcileActiveStreamMedia(connectionId, state, decFailed, audFailed);
            if (decFailed) {
                records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
                records_[connectionId].localEndingSinceMs = steadyNowMs();
                sendSparseWrite(
                    connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                    false);
            }
            if (audFailed) {
                if (!media_.hasActiveVideo()) {
                    emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
                    sendSparseWrite(connectionId,
                                    dish::screen::screenWriteFor(
                                        dish::screen::PlayAct::SystemStoppedSound, snap),
                                    false);
                } else {
                    records_[connectionId].soundFailedUntilMs =
                        steadyNowMs() + kTransientPillNoticeMs;
                }
            }
        } else if (state.stream.has_value()) {
            startStreamFromDto(connectionId, *state.stream);
        }
        break;
    case dish::screen::ViewerStep::ReopenNewStream:
        if (state.stream.has_value()) { startStreamFromDto(connectionId, *state.stream); }
        break;
    }
}

void MultiStreamController::startStreamFromDto(const QString& connectionId,
                                               const models::ScreenStreamDto& stream) {
    releaseOtherActiveStream(connectionId);
    const auto fail =
        media_.startStream(connectionId, stream, settings_.probedAudioOutputChannels());
    if (fail == MediaPipelineSupervisor::StartFailureKind::CryptoOrPeerInvalid) {
        applyWriteFailure(connectionId, 422, QString::fromLatin1(proto::kErrNothingPlayable),
                          !stream.video.has_value(), stream.video.has_value());
        return;
    }
    if (fail == MediaPipelineSupervisor::StartFailureKind::VideoDecoderFailed) {
        records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
        records_[connectionId].localEndingSinceMs = steadyNowMs();
        const auto snap = buildSnapshot(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        false);
        return;
    }
    if (fail == MediaPipelineSupervisor::StartFailureKind::AudioOutputFailed) {
        emitSoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        const auto snap = buildSnapshot(connectionId);
        sendSparseWrite(
            connectionId,
            dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap), false);
        return;
    }
    if (fail != MediaPipelineSupervisor::StartFailureKind::None) { return; }

    if (!stream.audio.has_value() && stream.video.has_value()) {
        const auto snap = buildSnapshot(connectionId);
        if (snap.audioRoute == dish::screen::AudioRoute::Off) {
            records_[connectionId].soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else if (snap.audioRoute == dish::screen::AudioRoute::Picture &&
                   (!snap.hostSoundKnown || snap.hostSoundSupported)) {
            records_[connectionId].soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        }
    }
    if (const auto recIt = records_.constFind(connectionId);
        recIt != records_.constEnd() && recIt->hasScreenState) {
        media_.updateActiveStreamMetadata(connectionId, recIt->lastState);
    }
    media_.publishTelemetrySnapshot();
    updateHousekeepingCadence();
}

void MultiStreamController::releaseOtherActiveStream(const QString& incomingConnId) {
    if (isMoonlightPlayOpen() && activeMoonlightHostUuid_ != incomingConnId) {
        activeMoonlightHostUuid_.clear();
        activeMoonlightAppId_.clear();
        activeMoonlightAppName_.clear();
        input_.resetSessionInputState();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        media_.frameExchange()->clear();
    }
    auto* act = media_.activeStream();
    if (act == nullptr || act->connectionId == incomingConnId || act->releaseSent) { return; }
    const QString prevConn = act->connectionId;
    const auto recIt = records_.find(prevConn);
    if (supportsMultiStream(prevConn) && recIt != records_.end() &&
        !recIt->activeMultiStreamId.isEmpty() && wifi_ != nullptr) {
        act->releaseSent = true;
        const QString sid = recIt->activeMultiStreamId;
        recIt->activeMultiStreamId.clear();
        wifi_->deleteScreenStream(prevConn, sid, /*stopApp=*/false,
                                  [](int, bool, const QString&) {});
        return;
    }
    const auto snap = buildSnapshot(prevConn);
    if (act->hasVideo || act->hasAudio) {
        act->releaseSent = true;
        sendSparseWrite(
            prevConn,
            dish::screen::screenWriteFor(dish::screen::PlayAct::OtherPcTookSoundOrPicture, snap),
            /*soundOnlyAct=*/false);
    }
}

void MultiStreamController::handleAudioDeviceLost(const QString& connectionId, bool soundAlone) {
    if (!soundAlone) {
        records_[connectionId].soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
    }
    const auto snap = buildSnapshot(connectionId);
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
                    /*soundOnlyAct=*/false);
    Q_EMIT stateChanged();
}

void MultiStreamController::handleFatalVideoDecoderFailure(const QString& connectionId) {
    const auto snap = buildSnapshot(connectionId);
    const bool keepSoundAlone = media_.hasActiveAudio() &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
    records_[connectionId].localEndingSinceMs = steadyNowMs();
    if (keepSoundAlone) {
        media_.stopVideoDecoderOnly();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        /*soundOnlyAct=*/false);
    } else {
        media_.stopActiveStream(true);
        activeStreamAppId_.clear();
        settings_.clearLiveSessionOverride();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap),
                        /*soundOnlyAct=*/false);
    }
    media_.updateMprisState();
    media_.updateSoundAloneTrayState();
    media_.updatePictureWakeHold();
    updateHousekeepingCadence();
    Q_EMIT stateChanged();
}

void MultiStreamController::handleStreamEndedOnWire(const QString& connectionId,
                                                    std::uint8_t reasonWire) {
    const auto reason = dish::screen::endReasonFromWire(reasonWire);
    if (reason == dish::screen::EndReason::AdminStopped) {
        // ERR-WIRE-13: AdminStopped (14) is terminal StayDown — zero auto-rejoin.
        PcRecord& rec = records_[connectionId];
        rec.activeMultiStreamId.clear();
        rec.localPictureEnd = dish::screen::PlayEndKind::AdminStopped;
        rec.localEndingSinceMs = steadyNowMs();
        media_.stopActiveStream(true);
        activeStreamAppId_.clear();
        settings_.clearLiveSessionOverride();
        updateHousekeepingCadence();
        Q_EMIT adminStoppedStream(connectionId, pcDisplayName(connectionId));
        Q_EMIT stateChanged();
        return;
    }
    fetchScreenState(connectionId);
}

void MultiStreamController::sendSparseWrite(const QString& connectionId,
                                            const dish::screen::SparseScreenWrite& write,
                                            bool soundOnlyAct) {
    if (wifi_ == nullptr || connectionId.isEmpty() || write.isEmpty()) { return; }
    models::ScreenWriteRequest req;
    if (write.app.has_value()) { req.app = QString::fromStdString(*write.app); }
    if (write.video.has_value()) { req.video = QString::fromStdString(*write.video); }
    if (write.audio.has_value()) { req.audio = QString::fromStdString(*write.audio); }
    if (write.keepStream && media_.activeStream() != nullptr &&
        media_.activeStream()->connectionId == connectionId) {
        const bool upgradingSoundOnlyToVideo = write.video.has_value() && *write.video == "self" &&
                                               media_.activeStream()->maxFrameBytes == 0U;
        if (!upgradingSoundOnlyToVideo) { req.keep = media_.activeStream()->streamId; }
    }
    if (write.needsViewer) {
        const int port = media_.ensureMediaSocketPort();
        req.viewer =
            settings_.buildViewerOffer(connectionId, port, media_.viewerIdentity().saltHex());
        const QString targetApp = req.app.value_or(currentPlayAppId());
        const auto resolved = settings_.resolvedStreamSettingsFor(connectionId, targetApp,
                                                                  /*includeLive=*/false);
        if (!resolved.effective.isDefaultAuto()) {
            req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
                resolved, resolved.display.chroma444Supported);
        }
        req.sessionMode = QString::fromLatin1(
            dish::screen::sessionModeWireToken(resolved.effective.sessionMode).data());
    }

    const bool videoAct = write.video.has_value() && *write.video == "self";
    PcRecord& rec = records_[connectionId];
    ++rec.writesInFlight;
    const bool sent = wifi_->writeScreen(
        connectionId, req, uiAcceptLanguage(),
        [this, connectionId, soundOnlyAct, videoAct](const models::ScreenResponse& resp) {
            if (auto it = records_.find(connectionId);
                it != records_.end() && it->writesInFlight > 0U) {
                --it->writesInFlight;
            }
            if (resp.ok()) {
                applyScreenResponse(connectionId, resp, soundOnlyAct);
            } else {
                applyWriteFailure(connectionId, resp.httpStatus, resp.error.value_or(QString()),
                                  soundOnlyAct, videoAct);
            }
        });
    if (!sent && rec.writesInFlight > 0U) { --rec.writesInFlight; }
}

void MultiStreamController::onLiveSettingsChanged(
    const dish::screen::ResolvedStreamSettings& before,
    const dish::screen::ResolvedStreamSettings& after) {
    const bool mlOpen = isMoonlightPlayOpen();
    const bool satActive = media_.activeStream() != nullptr;
    if (!mlOpen && !satActive) { return; }

    const auto path =
        dish::screen::classifyLiveReconfigurePath(before.effective, after.effective, mlOpen);
    if (path == dish::screen::LiveReconfigurePath::None) { return; }

    if (mlOpen && moonlight_ != nullptr) {
        if (after.effective.sessionMode != before.effective.sessionMode) {
            if (after.effective.sessionMode == dish::screen::SessionModePreference::Desktop) {
                input_.setPlayInputMode(QStringLiteral("desktop"), true);
            } else if (after.effective.sessionMode == dish::screen::SessionModePreference::Game) {
                input_.setPlayInputMode(QStringLiteral("game"), true);
            } else {
                input_.setPlayInputMode(activeMoonlightAppName_.compare(QLatin1String("Desktop"),
                                                                        Qt::CaseInsensitive) == 0
                                            ? QStringLiteral("desktop")
                                            : QStringLiteral("game"),
                                        false);
            }
        }
        if (path == dish::screen::LiveReconfigurePath::FastPath3) {
            settings_.beginReconfigure(QStringLiteral("switching"));
            const auto cfg = AudioVideoSettingsController::buildMoonlightStreamConfig(
                after, media_.videoCapabilities());
            if (!moonlight_->reconfigurePlayApp(activeMoonlightHostUuid_, cfg)) {
                settings_.finishReconfigure(ReconfigureNoticeKind::RestartStreamToApply);
            }
        }
        Q_EMIT stateChanged();
        return;
    }

    if (satActive && wifi_ != nullptr && media_.activeStream() != nullptr) {
        const QString connId = media_.activeStream()->connectionId;
        const bool streamHasVideo = media_.activeStream()->hasVideo;

        if (after.effective.sessionMode != before.effective.sessionMode && streamHasVideo) {
            if (after.effective.sessionMode == dish::screen::SessionModePreference::Auto) {
                QString autoMode = QStringLiteral("game");
                if (const auto recIt = records_.constFind(connId);
                    recIt != records_.constEnd() && recIt->hasScreenState) {
                    if (const auto& app = recIt->lastState.app; app.has_value()) {
                        const QString& curApp = app->id;
                        if (curApp == QLatin1String("desktop")) {
                            autoMode = QStringLiteral("desktop");
                        } else {
                            for (const auto& a : recIt->lastState.apps) {
                                if (a.id == curApp) {
                                    if (a.sessionModeHint == QLatin1String("desktop") ||
                                        isDesktopAppDto(a)) {
                                        autoMode = QStringLiteral("desktop");
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
                input_.setPlayInputMode(autoMode, false);
            } else {
                input_.setPlayInputMode(after.effective.sessionMode ==
                                                dish::screen::SessionModePreference::Desktop
                                            ? QStringLiteral("desktop")
                                            : QStringLiteral("game"),
                                        true);
            }
        }

        if (path != dish::screen::LiveReconfigurePath::FastPath1) {
            if (const auto hostCaps = settings_.hostScreenCapsFor(connId);
                hostCaps.has_value() && hostCaps->hasD103Metadata &&
                !hostCaps->liveReconfigureSupported) {
                settings_.finishReconfigure(ReconfigureNoticeKind::AppliesOnNextLaunch);
                Q_EMIT stateChanged();
                return;
            }
        }

        // DESK-EDGE-14: route live quick-settings writes to PATCH /api/screen/streams/:id
        // when speaking Protocol v8 with an activeMultiStreamId!
        const auto recIt = records_.constFind(connId);
        if (supportsMultiStream(connId) && recIt != records_.constEnd() &&
            !recIt->activeMultiStreamId.isEmpty()) {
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
            const bool expectPill = path != dish::screen::LiveReconfigurePath::FastPath1;
            if (expectPill) {
                settings_.beginReconfigure(path == dish::screen::LiveReconfigurePath::FastPath3
                                               ? QStringLiteral("switching")
                                               : QStringLiteral("applying"));
            }
            wifi_->patchScreenStream(
                connId, recIt->activeMultiStreamId, patch, uiAcceptLanguage(),
                [this, connId, expectPill](const models::MultiStreamResponseDto& resp) {
                    if (expectPill) {
                        settings_.finishReconfigure(
                            resp.ok() ? ReconfigureNoticeKind::None
                                      : ReconfigureNoticeKind::AppliesOnNextLaunch);
                    }
                    if (resp.ok()) {
                        if (resp.audioChannels > 0) {
                            media_.setLiveAudioChannels(
                                static_cast<std::uint8_t>(resp.audioChannels));
                        }
                        if (resp.fastPath == 3 && resp.stream.has_value() &&
                            resp.stream->media.has_value()) {
                            startStreamFromDto(connId, *resp.stream->media);
                        }
                        refreshMultiStreamState(connId);
                    }
                    Q_EMIT stateChanged();
                });
            Q_EMIT stateChanged();
            return;
        }

        // Legacy v6/v7 POST /api/screen (AUD-11: omit video:"self" during Sound-Alone!).
        models::ScreenWriteRequest req = AudioVideoSettingsController::buildLiveQuickSettingsWrite(
            after, after.display.chroma444Supported, streamHasVideo);
        if (path == dish::screen::LiveReconfigurePath::FastPath1) {
            req.keep = media_.activeStream()->streamId;
        } else if (path == dish::screen::LiveReconfigurePath::FastPath2) {
            req.keep = media_.activeStream()->streamId;
            const int port = media_.ensureMediaSocketPort();
            req.viewer =
                settings_.buildViewerOffer(connId, port, media_.viewerIdentity().saltHex());
            settings_.beginReconfigure(QStringLiteral("applying"));
        } else {
            const int port = media_.ensureMediaSocketPort();
            req.viewer =
                settings_.buildViewerOffer(connId, port, media_.viewerIdentity().saltHex());
            settings_.beginReconfigure(QStringLiteral("switching"));
        }

        const bool expectPill = path != dish::screen::LiveReconfigurePath::FastPath1;
        wifi_->writeScreen(connId, req, uiAcceptLanguage(),
                           [this, connId, expectPill](const models::ScreenResponse& resp) {
                               if (expectPill) {
                                   settings_.finishReconfigure(
                                       resp.ok() ? ReconfigureNoticeKind::None
                                                 : ReconfigureNoticeKind::AppliesOnNextLaunch);
                               }
                               if (resp.ok()) { applyScreenResponse(connId, resp, false); }
                               Q_EMIT stateChanged();
                           });
        Q_EMIT stateChanged();
    }
}

void MultiStreamController::playApp(const QString& connectionId, const QString& appId) {
    if (wifi_ == nullptr || connectionId.isEmpty() || appId.isEmpty()) { return; }
    PcRecord& rec = records_[connectionId];
    rec.localPictureEnd = dish::screen::PlayEndKind::None;

    auto* conn = wifi_->get(connectionId);
    const bool isLive = conn != nullptr && conn->state() == net::SessionState::Live;
    if (!isLive) {
        rec.pendingPlayAppId = appId;
        if (const auto srv = wifi_->resolveKnownServer(connectionId)) {
            wifi_->connectTo(*srv, net::ConnectIntent::UserInitiated);
        }
        Q_EMIT stateChanged();
        return;
    }

    const auto snap = buildSnapshot(connectionId);
    const auto write = dish::screen::screenWriteFor(dish::screen::PlayAct::TapTileOrPlayApp, snap,
                                                    appId.toStdString());
    const bool openingSurfaceHere = write.video.has_value() && *write.video == "self";
    const bool alreadyShowingHere =
        isSatellitePlayOpen() && media_.activeStream()->connectionId == connectionId;

    if (hooks_.bindUnboundPads) {
        const auto bound = hooks_.bindUnboundPads(connectionId);
        if (!bound.empty() && !openingSurfaceHere && !alreadyShowingHere) {
            Q_EMIT bindingsMade(connectionId, pcDisplayName(connectionId), bound);
        }
    }

    if (openingSurfaceHere) {
        releaseOtherActiveStream(connectionId);
        settings_.clearLiveSessionOverride();
    }
    activeStreamAppId_ = appId;
    sendSparseWrite(connectionId, write, /*soundOnlyAct=*/false);
    if (alreadyShowingHere) { Q_EMIT raisePlayWindowRequested(); }
}

void MultiStreamController::showScreenHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::None;
    const bool alreadyShowingHere =
        isSatellitePlayOpen() && media_.activeStream()->connectionId == connectionId;
    if (!alreadyShowingHere) { releaseOtherActiveStream(connectionId); }
    const auto snap = buildSnapshot(connectionId);
    if (alreadyShowingHere) {
        if (snap.audioRoute == dish::screen::AudioRoute::Off) {
            sendSparseWrite(connectionId,
                            dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                            /*soundOnlyAct=*/true);
        }
        Q_EMIT raisePlayWindowRequested();
        return;
    }
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::ShowHere, snap),
                    /*soundOnlyAct=*/false);
}

void MultiStreamController::showScreenOn(const QString& connectionId, const QString& target) {
    if (connectionId.isEmpty() || target.isEmpty()) { return; }
    if (target == QLatin1String("none")) {
        stopScreen(connectionId);
        return;
    }
    if (target == QLatin1String("self")) {
        showScreenHere(connectionId);
        return;
    }
    if (hooks_.bindUnboundPads) {
        const auto bound = hooks_.bindUnboundPads(connectionId);
        if (!bound.empty()) {
            Q_EMIT bindingsMade(connectionId, pcDisplayName(connectionId), bound);
        }
    }
    PcRecord& rec = records_[connectionId];
    rec.lastRequestedCastTargetId = target;
    rec.lastRequestedCastTargetName.clear();
    for (const auto& t : rec.castTargets.targets) {
        if (t.id == target) {
            rec.lastRequestedCastTargetName = t.name;
            break;
        }
    }
    const auto snap = buildSnapshot(connectionId);
    sendSparseWrite(
        connectionId,
        dish::screen::screenWriteFor(dish::screen::PlayAct::ShowOnCast, snap, target.toStdString()),
        /*soundOnlyAct=*/false);
}

void MultiStreamController::stopScreen(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = buildSnapshot(connectionId);
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap),
                    /*soundOnlyAct=*/false);
    if (media_.activeStream() != nullptr && media_.activeStream()->connectionId == connectionId &&
        media_.activeStream()->hasVideo) {
        media_.stopActiveStream(true);
        activeStreamAppId_.clear();
        settings_.clearLiveSessionOverride();
        updateHousekeepingCadence();
        Q_EMIT stateChanged();
    }
}

void MultiStreamController::toggleSoundHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = buildSnapshot(connectionId);
    const bool alreadyHere = snap.audioRoute == dish::screen::AudioRoute::Device &&
                             dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    if (alreadyHere) {
        media_.clearPausedSoundConnectionId();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        /*soundOnlyAct=*/false);
    } else {
        releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        /*soundOnlyAct=*/true);
    }
}

void MultiStreamController::setSoundRoute(const QString& connectionId, const QString& route) {
    if (connectionId.isEmpty()) { return; }
    // Normalize canonical Protocol v8 audio route tokens:
    //   "with_stream" | "device_only" | "pc_only" | "both" | "off"
    const QString v8Route =
        (route == QLatin1String("picture"))
            ? QStringLiteral("with_stream")
            : (route == QLatin1String("self")
                   ? QStringLiteral("device_only")
                   : (route == QLatin1String("none") ? QStringLiteral("off") : route));
    const bool isV8Route = v8Route == QLatin1String("with_stream") ||
                           v8Route == QLatin1String("device_only") ||
                           v8Route == QLatin1String("pc_only") ||
                           v8Route == QLatin1String("both") || v8Route == QLatin1String("off");

    // Protocol v8 4-mode audio routing via PATCH /api/screen/streams/:id.
    const auto recIt = records_.find(connectionId);
    if (supportsMultiStream(connectionId) && recIt != records_.end() &&
        !recIt->activeMultiStreamId.isEmpty() && wifi_ != nullptr && isV8Route) {
        recIt->mutedLocally =
            (v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only"));
        recIt->activeMultiStreamAudioRoute = v8Route;
        media_.setUserLocalSoundMuted(false);
        models::MultiStreamPatchRequest patch;
        patch.audioRoute = v8Route;
        wifi_->patchScreenStream(connectionId, recIt->activeMultiStreamId, patch,
                                 uiAcceptLanguage(),
                                 [this, connectionId](const models::MultiStreamResponseDto&) {
                                     refreshMultiStreamState(connectionId);
                                 });
        Q_EMIT stateChanged();
        return;
    }

    const auto snap = buildSnapshot(connectionId);
    const QString legacyRoute =
        (v8Route == QLatin1String("with_stream") || v8Route == QLatin1String("both"))
            ? QStringLiteral("picture")
            : ((v8Route == QLatin1String("device_only"))
                   ? QStringLiteral("self")
                   : ((v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only"))
                          ? QStringLiteral("none")
                          : route));
    if (legacyRoute == QLatin1String("self")) {
        records_[connectionId].mutedLocally = false;
        media_.setUserLocalSoundMuted(false);
        releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        /*soundOnlyAct=*/true);
    } else if (legacyRoute == QLatin1String("picture")) {
        records_[connectionId].mutedLocally = false;
        media_.setUserLocalSoundMuted(false);
        media_.clearPausedSoundConnectionId();
        const bool askingSoundForLocalPicture =
            isSatellitePlayOpen() && media_.activeStream()->connectionId == connectionId;
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        /*soundOnlyAct=*/askingSoundForLocalPicture);
    } else if (legacyRoute == QLatin1String("none")) {
        records_[connectionId].mutedLocally = true;
        media_.setUserLocalSoundMuted(false);
        media_.clearPausedSoundConnectionId();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundOff, snap),
                        /*soundOnlyAct=*/false);
    }
}

void MultiStreamController::setLocalSoundMuted(const QString& connectionId, bool muted) {
    if (connectionId.isEmpty() || media_.userLocalSoundMuted() == muted) { return; }
    media_.setUserLocalSoundMuted(muted);
    if (isMoonlightPlayOpen() && activeMoonlightHostUuid_ == connectionId &&
        moonlight_ != nullptr) {
        moonlight_->setPlayAudioMuted(muted);
    }
    Q_EMIT stateChanged();
    Q_EMIT statsChanged();
}

void MultiStreamController::closeApp(const QString& connectionId, const QString& appId,
                                     bool force) {
    if (connectionId.isEmpty()) { return; }
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        moonlight_->quitHostApp(connectionId);
        if (isMoonlightPlayOpen() && activeMoonlightHostUuid_ == connectionId) {
            leavePlaySurface();
        }
        return;
    }
    if (wifi_ == nullptr || appId.isEmpty()) { return; }
    PcRecord& rec = records_[connectionId];
    rec.stillRunningAppId.reset();
    rec.stillRunningAppName.clear();
    rec.stillRunningUntilMs = 0;
    rec.closingAppId = appId;
    rec.closingStartedMs = steadyNowMs();
    ++rec.writesInFlight;
    Q_EMIT stateChanged();

    const bool sent = wifi_->closeScreenApp(
        connectionId, appId, uiAcceptLanguage(),
        [this, connectionId](const models::ScreenResponse& resp) {
            if (auto it = records_.find(connectionId);
                it != records_.end() && it->writesInFlight > 0U) {
                --it->writesInFlight;
            }
            if (resp.ok()) { applyScreenResponse(connectionId, resp, false); }
        },
        force);
    if (!sent && rec.writesInFlight > 0U) { --rec.writesInFlight; }
}

void MultiStreamController::forceCloseApp(const QString& connectionId, const QString& appId) {
    closeApp(connectionId, appId, /*force=*/true);
}

void MultiStreamController::dismissStillRunningBanner(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    auto it = records_.find(connectionId);
    if (it == records_.end()) { return; }
    if (!it->stillRunningAppId.has_value() && it->stillRunningUntilMs == 0) { return; }
    it->stillRunningAppId.reset();
    it->stillRunningAppName.clear();
    it->stillRunningUntilMs = 0;
    Q_EMIT stateChanged();
}

void MultiStreamController::refreshTargets(const QString& connectionId) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    PcRecord& rec = records_[connectionId];
    if (rec.targetFetchInFlight) { return; }
    rec.targetFetchInFlight = true;
    if (!rec.hasCastTargets || rec.castTargets.searching) {
        rec.scanningTargets = true;
        Q_EMIT stateChanged();
    }

    const bool sent = wifi_->fetchScreenTargets(
        connectionId, [this, connectionId](const models::CastTargetsResponse& resp) {
            PcRecord& entry = records_[connectionId];
            entry.targetFetchInFlight = false;
            if (resp.ok()) {
                entry.hasCastTargets = true;
                entry.castTargets = *resp.data;
                entry.scanningTargets = entry.castTargets.searching;
            } else {
                entry.scanningTargets = false;
            }
            Q_EMIT stateChanged();
        });
    if (!sent) {
        rec.targetFetchInFlight = false;
        rec.scanningTargets = false;
    }
}

void MultiStreamController::leavePlaySurface() {
    if (power_.isReconnectingFromSleep()) {
        power_.clearSleepResume();
        Q_EMIT stateChanged();
        return;
    }
    if (isMoonlightPlayOpen()) {
        input_.releaseAllPlayKeys();
        input_.resetSessionInputState();
        activeMoonlightHostUuid_.clear();
        activeMoonlightAppId_.clear();
        activeMoonlightAppName_.clear();
        settings_.clearLiveSessionOverride();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        media_.frameExchange()->clear();
        Q_EMIT stateChanged();
        return;
    }
    if (!media_.hasActiveVideo()) { return; }
    input_.releaseAllPlayKeys();
    const QString connId = media_.activeStream()->connectionId;
    const auto snap = buildSnapshot(connId);
    const bool keepSoundAlone = media_.hasActiveAudio() &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    const auto recIt = records_.find(connId);
    if (supportsMultiStream(connId) && recIt != records_.end() &&
        !recIt->activeMultiStreamId.isEmpty()) {
        if (keepSoundAlone && wifi_ != nullptr) {
            media_.stopVideoDecoderOnly();
            recIt->activeMultiStreamHasVideo = false;
            models::MultiStreamPatchRequest patch;
            patch.displayMode = QStringLiteral("none");
            patch.audioRoute = QStringLiteral("device_only");
            wifi_->patchScreenStream(connId, recIt->activeMultiStreamId, patch, uiAcceptLanguage(),
                                     [this, connId](const models::MultiStreamResponseDto&) {
                                         refreshMultiStreamState(connId);
                                     });
            Q_EMIT stateChanged();
            return;
        }
        leaveMultiStream(connId, /*stopApp=*/false);
        return;
    }
    if (keepSoundAlone) {
        media_.stopVideoDecoderOnly();
        sendSparseWrite(connId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        /*soundOnlyAct=*/false);
        Q_EMIT stateChanged();
        return;
    }
    stopScreen(connId);
}

void MultiStreamController::stopSoundAlone() {
    QString connId;
    if (media_.activeStream() != nullptr && !media_.activeStream()->hasVideo &&
        media_.activeStream()->hasAudio) {
        connId = media_.activeStream()->connectionId;
        media_.stopActiveStream(true);
    }
    media_.clearPausedSoundConnectionId();
    media_.updateMprisState();
    media_.updateSoundAloneTrayState();
    updateHousekeepingCadence();
    if (!connId.isEmpty()) {
        const auto recIt = records_.find(connId);
        if (supportsMultiStream(connId) && recIt != records_.end() &&
            !recIt->activeMultiStreamId.isEmpty() && wifi_ != nullptr) {
            const QString sid = recIt->activeMultiStreamId;
            recIt->activeMultiStreamId.clear();
            wifi_->deleteScreenStream(
                connId, sid, /*stopApp=*/false,
                [this, connId](int, bool, const QString&) { refreshMultiStreamState(connId); });
            Q_EMIT stateChanged();
            return;
        }
        const auto snap = buildSnapshot(connId);
        sendSparseWrite(
            connId, dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
            /*soundOnlyAct=*/false);
        Q_EMIT stateChanged();
    }
}

void MultiStreamController::setPlaySurfaceVisible(bool visible) {
    media_.setPlaySurfaceVisible(visible);
}

void MultiStreamController::setMainWindowVisible(bool visible) {
    if (mainWindowVisible_ == visible) { return; }
    mainWindowVisible_ = visible;
    if (visible && pendingSoundEndNotice_ != dish::screen::SoundEndNotice::None) {
        const auto notice = pendingSoundEndNotice_;
        const std::int64_t ageMs = steadyNowMs() - pendingSoundEndAtMs_;
        pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
        pendingSoundEndAtMs_ = 0;
        if (ageMs < kLocalEndingTtlMs) { Q_EMIT soundEndedNotice(notice); }
    }
}

void MultiStreamController::cancelPendingPlay(const QString& connectionId) {
    auto it = records_.find(connectionId);
    if (it != records_.end() && it->pendingPlayAppId.has_value()) {
        it->pendingPlayAppId.reset();
        Q_EMIT stateChanged();
    }
}

void MultiStreamController::refreshMultiStreamState(const QString& connectionId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    fetchScreenState(connectionId);
    // ERR-WIRE-09: sole client roster endpoint — returns full Admin roster &
    // friendlyName displays for Admin, or caller-own + anonymous sessions for Guest.
    wifi_->fetchScreenStreams(connectionId,
                              [this, connectionId](const models::MultiStreamListResponseDto& resp) {
                                  if (!resp.ok()) { return; }
                                  applyMultiStreamList(connectionId, resp);
                                  Q_EMIT stateChanged();
                              });
    wifi_->fetchScreenDisplays(
        connectionId, [this, connectionId](const models::ScreenDisplaysResponseDto& resp) {
            if (!resp.ok()) { return; }
            PcRecord& rec = records_[connectionId];
            rec.displays = resp.displays;
            rec.vdd = resp.driver;
            rec.virtualDisplayAvailable = resp.virtualDisplayAvailable;
            rec.maxVirtualDisplays = resp.maxVirtualDisplays;
            rec.activeVirtualDisplays = resp.activeVirtualDisplays;
            if (!resp.separateScreenReason.isEmpty()) {
                rec.separateScreenReason = resp.separateScreenReason;
            }
            if (!resp.virtualDisplayUnavailableReason.isEmpty()) {
                rec.virtualDisplayUnavailableReason = resp.virtualDisplayUnavailableReason;
            }
            Q_EMIT stateChanged();
        });
}

void MultiStreamController::applyMultiStreamResponse(const QString& connectionId,
                                                     const models::MultiStreamResponseDto& resp) {
    if (!resp.ok()) {
        const QString rawCode = resp.code.value_or(resp.error.value_or(QString()));
        const auto kind =
            reducer::parseMultiStreamErrorCode(rawCode.toStdString(), resp.httpStatus);
        if (reducer::shouldRevokeScreenGrant(resp.httpStatus, rawCode.toStdString())) {
            records_[connectionId].grantWithdrawn = true;
        }
        Q_EMIT multiStreamErrorOccurred(connectionId, kind, resp.fallbackAttachDisplayId,
                                        resp.installedVersion, resp.bundledVersion);
        Q_EMIT stateChanged();
        return;
    }
    PcRecord& rec = records_[connectionId];
    if (resp.stream.has_value()) {
        const auto& st = *resp.stream;
        rec.activeMultiStreamId = st.streamId;
        rec.activeMultiStreamCreatedAtMs = steadyNowMs();
        rec.activeMultiStreamDisplayId = !resp.displayId.isEmpty() ? resp.displayId : st.displayId;
        rec.activeMultiStreamHasVideo =
            st.hasVideo || (st.media.has_value() && st.media->video.has_value());
        rec.activeMultiStreamHasAudio =
            st.hasAudio || (st.media.has_value() && st.media->audio.has_value());
        rec.activeMultiStreamAudioRoute = st.audioRoute;
        rec.activeMultiStreamInputPolicy =
            !resp.inputPolicy.isEmpty() ? resp.inputPolicy : st.inputPolicy;
        if (st.media.has_value()) { startStreamFromDto(connectionId, *st.media); }
    }
    if (resp.legacyState.has_value()) {
        models::ScreenResponse synthetic;
        synthetic.state = resp.legacyState;
        synthetic.httpStatus = resp.httpStatus;
        synthetic.reachable = true;
        applyScreenResponse(connectionId, synthetic, false);
    }
    refreshMultiStreamState(connectionId);
    Q_EMIT stateChanged();
}

void MultiStreamController::joinExistingStream(const QString& connectionId,
                                               const QString& streamOrDisplayId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    const int port = media_.ensureMediaSocketPort();
    QString targetDisplayId;
    if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
        // 1. Match explicit streamId in multiStreams.
        if (!streamOrDisplayId.isEmpty()) {
            for (const auto& st : recIt->multiStreams) {
                if (st.streamId == streamOrDisplayId && !st.displayId.isEmpty()) {
                    targetDisplayId = st.displayId;
                    break;
                }
            }
        }
        // 2. Match explicit displayId in sessions or displays (Guest Join path, MS-LIN-04).
        if (targetDisplayId.isEmpty() && !streamOrDisplayId.isEmpty()) {
            for (const auto& s : recIt->sessions) {
                if (s.displayId == streamOrDisplayId) {
                    targetDisplayId = s.displayId;
                    break;
                }
            }
        }
        if (targetDisplayId.isEmpty() && !streamOrDisplayId.isEmpty()) {
            for (const auto& d : recIt->displays) {
                if (d.id == streamOrDisplayId) {
                    targetDisplayId = d.id;
                    break;
                }
            }
        }
        // 3. Pick first joinable other-viewer session.
        if (targetDisplayId.isEmpty()) {
            for (const auto& s : recIt->sessions) {
                if (s.joinable && !s.isOwn && !s.displayId.isEmpty()) {
                    targetDisplayId = s.displayId;
                    break;
                }
            }
        }
        // 4. Pick first display currently in use (attachCount > 0).
        if (targetDisplayId.isEmpty()) {
            for (const auto& d : recIt->displays) {
                if (d.attachCount > 0 && !d.id.isEmpty()) {
                    targetDisplayId = d.id;
                    break;
                }
            }
        }
        // 5. Fallback to primary display.
        if (targetDisplayId.isEmpty()) {
            for (const auto& d : recIt->displays) {
                if (d.primary && !d.id.isEmpty()) {
                    targetDisplayId = d.id;
                    break;
                }
            }
        }
    }
    const auto resolved =
        settings_.resolvedStreamSettingsFor(connectionId, QString(), /*includeLive=*/false);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = std::move(targetDisplayId);
    // ERR-WIRE-08: app MUST be omitted on attach (Join).
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = settings_.buildViewerOffer(connectionId, port, media_.viewerIdentity().saltHex());
    // MS-LIN-04: always send client quickSettings on Join.
    req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
        resolved, resolved.display.chroma444Supported);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void MultiStreamController::createVirtualStream(const QString& connectionId, const QString& appId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        playApp(connectionId, appId.isEmpty() ? QStringLiteral("desktop") : appId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    const int port = media_.ensureMediaSocketPort();
    const auto resolved =
        settings_.resolvedStreamSettingsFor(connectionId, appId, /*includeLive=*/false);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("create_virtual");
    req.virtualWidth = resolved.resolvedWidth;
    req.virtualHeight = resolved.resolvedHeight;
    req.virtualRefreshHz = resolved.resolvedFps;
    req.virtualHdr10 = resolved.resolvedHdr10;
    req.app = appId;
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = settings_.buildViewerOffer(connectionId, port, media_.viewerIdentity().saltHex());
    req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
        resolved, resolved.display.chroma444Supported);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void MultiStreamController::createStreamOnPhysicalDisplay(const QString& connectionId,
                                                          const QString& displayId,
                                                          const QString& appId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr || displayId.isEmpty()) {
        playApp(connectionId, appId.isEmpty() ? QStringLiteral("desktop") : appId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    const int port = media_.ensureMediaSocketPort();
    const auto resolved =
        settings_.resolvedStreamSettingsFor(connectionId, appId, /*includeLive=*/false);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = displayId;
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = settings_.buildViewerOffer(connectionId, port, media_.viewerIdentity().saltHex());
    req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
        resolved, resolved.display.chroma444Supported);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void MultiStreamController::takeOverStream(const QString& connectionId, const QString& streamId,
                                           const QString& appId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    const int port = media_.ensureMediaSocketPort();
    QString targetDisplayId;
    if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
        for (const auto& st : recIt->multiStreams) {
            if (st.streamId == streamId && !st.displayId.isEmpty()) {
                targetDisplayId = st.displayId;
                break;
            }
        }
        if (targetDisplayId.isEmpty()) {
            for (const auto& s : recIt->sessions) {
                if (!s.isOwn && !s.displayId.isEmpty()) {
                    targetDisplayId = s.displayId;
                    break;
                }
            }
        }
    }
    const auto resolved =
        settings_.resolvedStreamSettingsFor(connectionId, appId, /*includeLive=*/false);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = std::move(targetDisplayId);
    req.app = appId;
    req.takeOver = true;
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = settings_.buildViewerOffer(connectionId, port, media_.viewerIdentity().saltHex());
    req.quickSettings = AudioVideoSettingsController::serializeQuickSettingsJson(
        resolved, resolved.display.chroma444Supported);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void MultiStreamController::leaveMultiStream(const QString& connectionId, bool stopApp) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    PcRecord& rec = records_[connectionId];
    const QString sid = rec.activeMultiStreamId;
    rec.activeMultiStreamId.clear();
    media_.stopActiveStream(true);
    activeStreamAppId_.clear();
    settings_.clearLiveSessionOverride();
    updateHousekeepingCadence();
    if (!sid.isEmpty() && supportsMultiStream(connectionId)) {
        wifi_->deleteScreenStream(connectionId, sid, stopApp,
                                  [this, connectionId](int, bool, const QString&) {
                                      refreshMultiStreamState(connectionId);
                                  });
    }
    Q_EMIT stateChanged();
}

void MultiStreamController::setStreamInputPolicy(const QString& connectionId,
                                                 const QString& streamId,
                                                 const QString& targetDeviceId,
                                                 const QString& policy) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    wifi_->setStreamInputPolicy(
        connectionId, streamId, targetDeviceId, policy,
        [this, connectionId](int, bool, const QString&) { refreshMultiStreamState(connectionId); });
}

void MultiStreamController::setRosterPanicMute(const QString& connectionId, bool muted) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    records_[connectionId].panicMuteGuests = muted;
    Q_EMIT stateChanged();
    wifi_->setRosterPanicMute(connectionId, muted, [this, connectionId](int, bool, const QString&) {
        refreshMultiStreamState(connectionId);
    });
}

void MultiStreamController::setCastOverlay(const QString& connectionId, const QString& mode) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    const auto wire = dish::screen::castOverlayWireToken(mode.toStdString());
    const QString norm = QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size()));
    records_[connectionId].castOverlayMode = norm;
    Q_EMIT stateChanged();
    wifi_->setCastOverlay(connectionId, models::CastOverlayRequest{norm},
                          [](int, bool, const QString&) {});
}

void MultiStreamController::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                             const QString& appName) {
    if (moonlight_ == nullptr || hostUuid.isEmpty()) { return; }
    releaseOtherActiveStream(hostUuid);
    media_.stopActiveStream(true);
    activeStreamAppId_.clear();
    input_.resetSessionInputState();
    settings_.clearLiveSessionOverride();

    const auto resolved =
        settings_.resolvedStreamSettingsFor(hostUuid, appId, /*includeLive=*/false);
    const moonrtsp::StreamConfig cfg = AudioVideoSettingsController::buildMoonlightStreamConfig(
        resolved, media_.videoCapabilities());

    if (hooks_.bindUnboundPads) { static_cast<void>(hooks_.bindUnboundPads(hostUuid)); }
    if (resolved.effective.sessionMode == dish::screen::SessionModePreference::Desktop) {
        input_.setPlayInputMode(QStringLiteral("desktop"), true);
    } else if (resolved.effective.sessionMode == dish::screen::SessionModePreference::Game) {
        input_.setPlayInputMode(QStringLiteral("game"), true);
    } else {
        input_.setPlayInputMode(appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0
                                    ? QStringLiteral("desktop")
                                    : QStringLiteral("game"),
                                false);
    }
    activeMoonlightHostUuid_ = hostUuid;
    activeMoonlightAppId_ = appId;
    activeMoonlightAppName_ = appName;
    moonlight_->startPlayApp(hostUuid, appId, appName, cfg, media_.frameExchange(),
                             media_.videoCapabilities(), priority_);
    Q_EMIT stateChanged();
}

void MultiStreamController::lowerBitrateForCongestion() {
    const QString activePc = playSurfaceConnectionId();
    const QString activeApp = currentPlayAppId();
    const auto resolved = settings_.resolvedStreamSettingsFor(activePc, activeApp,
                                                              /*includeLive=*/true);
    const int currentKbps =
        resolved.effective.maxBitrateKbps > 0 ? resolved.effective.maxBitrateKbps : 40000;
    dish::screen::StreamSettingsOverride patch;
    patch.maxBitrateKbps = std::max(5000, currentKbps / 2);
    if (playSurfaceOpen()) {
        settings_.applyLiveVideoSettings(patch, activePc, activeApp);
    } else {
        auto qs = settings_.quickSettings();
        qs.maxBitrateKbps = *patch.maxBitrateKbps;
        settings_.setQuickSettings(qs, activePc, activeApp);
    }
}

void MultiStreamController::switchCodecToH264() {
    const QString activePc = playSurfaceConnectionId();
    const QString activeApp = currentPlayAppId();
    dish::screen::StreamSettingsOverride patch;
    patch.codec = dish::screen::CodecPreference::H264;
    if (playSurfaceOpen()) {
        settings_.applyLiveVideoSettings(patch, activePc, activeApp);
    } else {
        auto qs = settings_.quickSettings();
        qs.codec = dish::screen::CodecPreference::H264;
        settings_.setQuickSettings(qs, activePc, activeApp);
    }
}

void MultiStreamController::refreshAppLibrary(const QString& connectionId) {
    library_.refreshAppLibrary(connectionId, uiAcceptLanguage());
}

std::vector<LibraryAppItem>
MultiStreamController::sortedAppsFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    const models::ScreenStateDto* liveState =
        (it != records_.constEnd() && it->hasScreenState) ? &it->lastState : nullptr;
    const QList<models::ScreenAppDto> remembered =
        it != records_.constEnd() ? it->rememberedApps : QList<models::ScreenAppDto>{};
    const std::optional<QString> closingId =
        it != records_.constEnd() ? it->closingAppId : std::nullopt;
    const std::optional<QString> stillRunningId =
        it != records_.constEnd() ? it->stillRunningAppId : std::nullopt;
    return library_.sortedAppsFor(connectionId, liveState, remembered, closingId, stillRunningId,
                                  isMoonlightPlayOpen() ? activeMoonlightHostUuid_ : QString(),
                                  isMoonlightPlayOpen() ? activeMoonlightAppId_ : QString(),
                                  [this](const QString& pcId, const QString& appId) {
                                      return settings_.hasGameStreamOverride(pcId, appId);
                                  });
}

dish::screen::ScreenSnapshot
MultiStreamController::buildSnapshot(const QString& connectionId) const {
    dish::screen::ScreenSnapshot s;
    if (wifi_ == nullptr) { return s; }

    const auto* conn = wifi_->get(connectionId);
    const auto it = records_.constFind(connectionId);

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

    if (it != records_.constEnd()) {
        s.hasPendingStart = it->pendingPlayAppId.has_value();
        if (it->grantWithdrawn) {
            s.screenGranted = false;
            s.screenGrantAsked = true;
        }
        s.localPictureEnd = it->localPictureEnd;
        if (it->hasScreenState) {
            const models::ScreenStateDto& st = it->lastState;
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
                    st.stream->viewerTag ==
                    QString::fromStdString(media_.viewerIdentity().tagHex());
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
MultiStreamController::buildMultiStreamPcState(const QString& connectionId) const {
    reducer::MultiStreamPcState st;
    st.speaksV8 = supportsMultiStream(connectionId);
    const auto snap = buildSnapshot(connectionId);
    st.screenGranted = snap.screenGranted;
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd()) { return st; }

    st.callerRole = reducer::parseCallerRole(it->callerRole.toStdString());
    if (it->isAdmin) { st.callerRole = reducer::CallerRole::Admin; }
    st.otherActiveVideoStreams =
        static_cast<std::uint32_t>(std::max(0, it->otherActiveVideoStreams));
    st.activeViewerCount = static_cast<std::uint32_t>(std::max(0, it->activeViewerCount));
    st.canCreateVirtualDisplay = it->canCreateVirtualDisplay || it->virtualDisplayAvailable;
    st.hasUnusedPhysicalDisplay = it->hasUnusedPhysicalDisplay;
    st.canStartSeparateScreen =
        it->canStartSeparateScreen || st.canCreateVirtualDisplay || st.hasUnusedPhysicalDisplay;
    st.separateScreenReason =
        reducer::parseSeparateScreenReason(it->separateScreenReason.toStdString());
    st.virtualDisplayUnavailableReason =
        reducer::parseSeparateScreenReason(it->virtualDisplayUnavailableReason.toStdString());
    st.panicMutedGuests = it->panicMuteGuests;
    st.maxVirtualDisplays = static_cast<std::uint32_t>(std::max(0, it->maxVirtualDisplays));
    st.activeVirtualDisplays = static_cast<std::uint32_t>(std::max(0, it->activeVirtualDisplays));
    st.vdd.id = it->vdd.id.toStdString();
    st.vdd.installed = it->vdd.installed;
    st.vdd.version = it->vdd.version.toStdString();
    st.vdd.bundledVersion = it->vdd.bundledVersion.toStdString();
    st.vdd.versionState =
        reducer::parseVirtualDisplayVersionState(it->vdd.versionState.toStdString());
    st.vdd.maxDisplays = it->vdd.maxDisplays;

    for (const auto& d : it->displays) {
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
    for (const auto& s : it->sessions) {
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

    const bool activeHere =
        media_.activeStream() != nullptr && media_.activeStream()->connectionId == connectionId;
    if (!it->activeMultiStreamId.isEmpty() || activeHere) {
        reducer::ActiveV8Stream own;
        own.streamId = it->activeMultiStreamId.toStdString();
        own.mediaStreamId = activeHere ? media_.activeStream()->streamId : 0U;
        own.displayId = it->activeMultiStreamDisplayId.toStdString();
        own.hasVideo = activeHere ? media_.activeStream()->hasVideo : it->activeMultiStreamHasVideo;
        own.hasAudio = activeHere ? media_.activeStream()->hasAudio : it->activeMultiStreamHasAudio;
        own.createdAtMs = it->activeMultiStreamCreatedAtMs;
        st.ownStream = std::move(own);
    }

    const auto videoPlace = dish::screen::effectiveVideoOn(snap);
    st.legacyVideoOnOther = (videoPlace == dish::screen::PlaceOn::Other);
    st.legacyVideoOnSelf = (videoPlace == dish::screen::PlaceOn::Self);
    st.castingActive = (videoPlace == dish::screen::PlaceOn::Cast);
    st.castTargetName = snap.videoCastName;
    const bool otherViewer = reducer::hasOtherActiveViewer(st);
    if (activeHere && media_.activeStream()->hasVideo) {
        st.phase = reducer::MultiStreamPhase::LiveHere;
    } else if (activeHere && media_.activeStream()->hasAudio) {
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

void MultiStreamController::fillPcView(PcRecordView& v, const QString& id, const QString& name,
                                       const QString& address, bool live) const {
    v.connectionId = id;
    v.name = name;
    v.address = address;
    v.live = live;
    v.isMoonlight = false;
    const auto* conn = wifi_ != nullptr ? wifi_->get(id) : nullptr;
    const auto remembered = wifi_ != nullptr ? wifi_->rememberedScreenGrant(id) : std::nullopt;
    const auto it = records_.constFind(id);
    v.screenGrantedNow = conn != nullptr && conn->screenGrant().granted;
    v.grantedThisRun = it != records_.constEnd() && it->grantedThisRun;
    v.rememberedGranted = remembered.has_value() && remembered->granted;
    v.snapshot = buildSnapshot(id);
    v.playStatus = dish::screen::playStatusFor(v.snapshot, /*isDesktop=*/true);
    v.playActions = dish::screen::playCardActionsFor(v.snapshot, /*isDesktop=*/true);
    v.grantVerdict = dish::screen::screenGrantVerdictFor(v.snapshot);
    v.supportsMultiStream = supportsMultiStream(id);
    v.msState = buildMultiStreamPcState(id);
    v.cta = reducer::derivePlayCta(v.msState, /*isMoonlight=*/false);
    v.canWake = !live && power_.canWakePc(id);
    v.waking = power_.isWakingPc(id);

    const std::int64_t now = steadyNowMs();
    if (it != records_.constEnd()) {
        v.hasScreenState = it->hasScreenState;
        v.lastState = it->lastState;
        v.rememberedApps = it->rememberedApps;
        v.closingAppId = it->closingAppId;
        v.stillRunningAppId = it->stillRunningAppId;
        v.stillRunningAppName = it->stillRunningAppName;
        v.stillRunningTransient =
            it->stillRunningAppId.has_value() || it->stillRunningUntilMs > now;
        v.soundFailedTransient = it->soundFailedUntilMs > now;
        v.soundOffTransient = it->soundOffUntilMs > now;
        v.mutedLocally = it->mutedLocally;
        v.castTargets = it->castTargets;
        v.hasCastTargets = it->hasCastTargets;
        v.scanningTargets = it->scanningTargets;
        v.castOverlayMode = castOverlayModeFor(id);
        v.displays = it->displays;
        v.vdd = it->vdd;
        v.multiStreams = it->multiStreams;
        v.sessions = it->sessions;
        v.roster = it->roster;
        v.activeMultiStreamId = it->activeMultiStreamId;
        v.isAdmin = it->isAdmin;
        v.panicMuteGuests = it->panicMuteGuests;
        v.maxVirtualDisplays = it->maxVirtualDisplays;
        v.activeVirtualDisplays = it->activeVirtualDisplays;
        v.activeViewerCount = std::max(it->activeViewerCount, static_cast<int>(it->roster.size()));
        v.canJoinActiveStream = it->canJoinActiveStream;
        v.canStartSeparateScreen = v.msState.canStartSeparateScreen;
        v.canCreateVirtualDisplay = v.msState.canCreateVirtualDisplay;
        v.hasUnusedPhysicalDisplay = v.msState.hasUnusedPhysicalDisplay;
        v.separateScreenReason = it->separateScreenReason;
        v.virtualDisplayUnavailableReason = it->virtualDisplayUnavailableReason;
        v.hasOtherViewer = reducer::hasOtherActiveViewer(v.msState);
        for (const auto& st : it->multiStreams) {
            const bool isOwn = st.isOwnStream || (!it->activeMultiStreamId.isEmpty() &&
                                                  st.streamId == it->activeMultiStreamId);
            if (!isOwn) {
                v.hasOtherViewer = true;
                break;
            }
        }
    }
}

std::vector<PcRecordView> MultiStreamController::knownPcViews() const {
    std::vector<PcRecordView> out;
    QSet<QString> satIps;
    if (wifi_ != nullptr) {
        for (const auto& pc : collectKnownPcs(wifi_)) {
            if (!pc.address.isEmpty()) { satIps.insert(pc.address); }
            PcRecordView v;
            fillPcView(v, pc.id, pc.name, pc.address, pc.live);
            out.push_back(std::move(v));
        }
    }
    if (moonlight_ != nullptr) {
        for (const auto& mrow : moonlight_->rows()) {
            if (!mrow.paired) { continue; }
            if (!mrow.address.isEmpty() && satIps.contains(mrow.address)) { continue; }
            PcRecordView v;
            v.connectionId = mrow.uuid;
            v.name = mrow.name;
            v.address = mrow.address;
            v.live = mrow.discovered;
            v.isMoonlight = true;
            v.moonlightVendor = mrow.vendor;
            v.moonlightDiscovered = mrow.discovered;
            v.moonlightMacAddress = mrow.macAddress;
            v.moonlightLastAppId = mrow.lastAppId;
            v.moonlightLastAppName = mrow.lastAppName;
            v.canWake = !mrow.discovered && !mrow.macAddress.isEmpty();
            v.waking = power_.isWakingPc(mrow.uuid);
            out.push_back(std::move(v));
        }
    }
    return out;
}

std::optional<PcRecordView> MultiStreamController::pcViewFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return std::nullopt; }
    if (wifi_ != nullptr) {
        for (const auto& pc : collectKnownPcs(wifi_)) {
            if (pc.id == connectionId) {
                PcRecordView v;
                fillPcView(v, pc.id, pc.name, pc.address, pc.live);
                return v;
            }
        }
        // Disconnected or unknown records still project a valid screenSection when wifi_ exists.
        PcRecordView v;
        fillPcView(v, connectionId, pcDisplayName(connectionId), QString(), false);
        return v;
    }
    return std::nullopt;
}

dish::screen::HostPipelineDecision
MultiStreamController::hostPipelineFor(const QString& connectionId) const {
    dish::screen::HostPipelineInput pipeIn;
    const auto snap = buildSnapshot(connectionId);
    const bool soundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    pipeIn.capsHostSoundSupported = soundSupported;
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(connectionId); conn != nullptr) {
            if (const auto& optCaps = conn->lastCapabilities(); optCaps.has_value()) {
                const auto& caps = *optCaps;
                const auto& scr = caps.hostScreenDetail;
                const auto& snd = caps.hostSoundDetail;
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
    if (const auto it = records_.constFind(connectionId);
        it != records_.constEnd() && it->hasScreenState) {
        if (const auto& optStream = it->lastState.stream; optStream.has_value()) {
            const auto& stream = *optStream;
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
    }
    return dish::screen::deriveHostPipeline(pipeIn);
}

ActivePlayView MultiStreamController::activePlayView() const {
    ActivePlayView out;
    out.open = playSurfaceOpen();
    if (!out.open) { return out; }

    out.soundOutputName = settings_.probedAudioOutputName();
    out.soundMaxChannels = settings_.probedAudioOutputChannels();
    out.inputMode = input_.playInputMode();
    out.reconfigureStatus = settings_.reconfigureStatus();
    out.reconfigureNoticeKind = settings_.reconfigureNoticeKind();

    const source::screen::PictureStats pic = media_.frameExchange()->stats();

    if (power_.isReconnectingFromSleep()) {
        out.reconnecting = true;
        out.isMoonlight = power_.sleepResumeWasMoonlight();
        out.connectionId = power_.sleepResumeConnId();
        out.pcName = pcDisplayName(out.connectionId);
        out.appId = power_.sleepResumeAppId();
        out.telemetryInput.width = static_cast<int>(pic.width);
        out.telemetryInput.height = static_cast<int>(pic.height);
        out.telemetryInput.fps = pic.fps10x > 0U ? static_cast<int>((pic.fps10x + 5U) / 10U) : 0;
        out.telemetryInput.audio = dish::screen::TelemetryAudioState::Off;
        return out;
    }

    if (isMoonlightPlayOpen()) {
        out.isMoonlight = true;
        out.connectionId = activeMoonlightHostUuid_;
        out.pcName = pcDisplayName(activeMoonlightHostUuid_);
        out.appId = activeMoonlightAppId_;
        out.appName = activeMoonlightAppName_;
        out.appIsDesktop =
            activeMoonlightAppName_.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
        out.hasFirstFrame = media_.frameExchange()->frameCount() > 0ULL;
        out.mutedLocally = media_.userLocalSoundMuted();
        out.userLocalSoundMuted = media_.userLocalSoundMuted();
        out.hostSoundSupported = true;
        out.audioReceiving = true;
        out.soundPlaying = !media_.userLocalSoundMuted();
        out.soundChannels =
            settings_
                .resolvedStreamSettingsFor(activeMoonlightHostUuid_, activeMoonlightAppId_, true)
                .resolvedAudioChannels;
        out.pillSoundAction = media_.userLocalSoundMuted()
                                  ? dish::screen::PlayPillSoundAction::Unmute
                                  : dish::screen::PlayPillSoundAction::Mute;
        out.hdrActive = moonlight_ != nullptr && moonlight_->activePlayHdr10();
        const moonwire::HdrMetadata mlMeta =
            moonlight_ != nullptr ? moonlight_->activePlayHdrMetadata() : moonwire::HdrMetadata{};
        out.hdrMaxLuminanceNits = static_cast<int>(mlMeta.maxDisplayLuminance);
        out.hdrMinLuminanceTenThousandths = static_cast<int>(mlMeta.minDisplayLuminance);
        out.hdrMaxCll = static_cast<int>(mlMeta.maxContentLightLevel);
        out.hdrMaxFall = static_cast<int>(mlMeta.maxFrameAverageLightLevel);
        if (out.reconfigureStatus.isEmpty() && moonlight_ != nullptr &&
            moonlight_->activePlayReconfiguring()) {
            out.reconfigureStatus = QStringLiteral("switching");
        }
        out.telemetryInput.width = static_cast<int>(pic.width);
        out.telemetryInput.height = static_cast<int>(pic.height);
        const dish::screen::ViewerCounters* mc =
            moonlight_ != nullptr ? moonlight_->activePlayCounters() : nullptr;
        if (pic.fps10x > 0U) {
            out.telemetryInput.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
        } else if (mc != nullptr) {
            out.telemetryInput.fps =
                static_cast<int>(mc->shownPerSecond.load(std::memory_order_relaxed));
        }
        out.telemetryInput.codec = "moonlight";
        if (mc != nullptr) {
            const std::uint64_t latUs = mc->latencyUs.load(std::memory_order_relaxed);
            if (latUs != dish::screen::kUnknownUs) {
                out.telemetryInput.latencyUs = latUs;
            } else if (pic.width > 0U && pic.delayMs > 0U) {
                out.telemetryInput.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
            }
            const std::uint64_t rttUs = mc->roundTripUs.load(std::memory_order_relaxed);
            if (rttUs != dish::screen::kUnknownUs) { out.telemetryInput.roundTripUs = rttUs; }
            const std::uint16_t dec10 = mc->decode10us.load(std::memory_order_relaxed);
            if (dec10 > 0U) {
                out.telemetryInput.decodeUs = static_cast<std::uint64_t>(dec10) * 10ULL;
            }
            out.telemetryInput.bitsPerSecond = mc->bitsPerSecond.load(std::memory_order_relaxed);
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            out.telemetryInput.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }
        out.telemetryInput.audio = media_.userLocalSoundMuted()
                                       ? dish::screen::TelemetryAudioState::Off
                                       : dish::screen::TelemetryAudioState::On;
        return out;
    }

    const auto* act = media_.activeStream();
    if (act == nullptr || !act->hasVideo) { return out; }

    out.isSatellite = true;
    out.connectionId = act->connectionId;
    out.pcName = pcDisplayName(act->connectionId);
    const auto it = records_.constFind(act->connectionId);
    const PcRecord* rec = it != records_.constEnd() ? &(*it) : nullptr;
    const auto snap = buildSnapshot(act->connectionId);
    const std::int64_t now = steadyNowMs();

    if (rec != nullptr && rec->hasScreenState && rec->lastState.app.has_value()) {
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

    out.hasFirstFrame = media_.frameExchange()->frameCount() > 0ULL;
    const bool faltering = snap.connection == dish::screen::PcConnectionIssue::Faltering;
    out.viewerStalled = media_.viewerStalled() || faltering;
    out.cannotCapture = media_.cannotCapture();
    out.closingApp = rec != nullptr && rec->closingAppId.has_value() && !out.appId.isEmpty() &&
                     *rec->closingAppId == out.appId;
    out.appStillRunning = rec != nullptr && rec->stillRunningAppId.has_value();
    out.stillRunningAppId = out.appStillRunning ? *rec->stillRunningAppId : QString();
    out.stillRunningAppName =
        out.appStillRunning
            ? (!rec->stillRunningAppName.isEmpty() ? rec->stillRunningAppName : out.appName)
            : QString();
    out.stillRunningTransient =
        out.appStillRunning || (rec != nullptr && rec->stillRunningUntilMs > now);
    out.soundFailedTransient = rec != nullptr && rec->soundFailedUntilMs > now;
    out.soundOffTransient = rec != nullptr && rec->soundOffUntilMs > now;
    out.mutedLocally = (rec != nullptr && rec->mutedLocally) || media_.userLocalSoundMuted();
    out.userLocalSoundMuted = media_.userLocalSoundMuted();
    out.hostSoundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    out.pillSoundAction =
        dish::screen::playPillSoundActionFor(snap, rec != nullptr && rec->mutedLocally);
    out.audioReceiving = act->hasAudio && act->audio != nullptr;
    out.soundPlaying = out.audioReceiving && act->audio->isPlaying();
    out.soundBackend =
        out.audioReceiving
            ? QString::fromLatin1(source::screen::audioOutputBackendName(act->audio->backend()))
            : QString();
    out.soundChannels = act->audioChannels;
    out.soundWaitingFrames = out.audioReceiving ? static_cast<int>(act->audio->waitingFrames()) : 0;
    out.soundWantedFrames = out.audioReceiving ? static_cast<int>(act->audio->wantedFrames()) : 0;
    out.soundUnderruns = out.audioReceiving ? static_cast<int>(act->audio->underruns()) : 0;
    out.audioRoute = QStringLiteral("with_stream");

    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(act->connectionId); conn != nullptr) {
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
    if (rec != nullptr && supportsMultiStream(act->connectionId) &&
        !rec->activeMultiStreamAudioRoute.isEmpty()) {
        out.audioRoute = rec->activeMultiStreamAudioRoute;
    }
    const int effCh = out.soundChannels > 0 ? out.soundChannels : 2;
    if (out.soundBitrateKbps <= 0) {
        out.soundBitrateKbps = effCh >= 8 ? 320 : (effCh >= 6 ? 256 : (effCh == 1 ? 80 : 128));
    }

    out.hdrActive = act->videoHdr10 || (act->counters != nullptr &&
                                        act->counters->hdr10Active.load(std::memory_order_relaxed));
    const source::screen::DisplayColorProbeInfo dprobe =
        source::screen::probeDisplayColorForScreen(settings_.activePlayScreen());
    out.hdrMaxLuminanceNits = dprobe.maxLuminanceNits > 0 ? dprobe.maxLuminanceNits : 1000;
    out.codec = act->videoCodec;
    out.captureStrategy = act->captureStrategy;
    out.cursorSeparate = rec != nullptr && rec->hasScreenState && rec->lastState.cursorSeparate;
    out.supportsMultiStream = supportsMultiStream(act->connectionId);
    out.activeMultiStreamId = rec != nullptr ? rec->activeMultiStreamId : QString();
    out.viewerCount =
        rec != nullptr ? std::max(rec->activeViewerCount, static_cast<int>(rec->roster.size())) : 1;
    out.isAdmin = rec != nullptr && rec->isAdmin;
    out.panicMuteGuests = rec != nullptr && rec->panicMuteGuests;

    if (act->clock != nullptr) {
        const std::uint64_t nowUs = act->clock->nowUs();
        const std::uint64_t heardUs = act->counters != nullptr
                                          ? act->counters->heardUs.load(std::memory_order_relaxed)
                                          : dish::screen::kUnknownUs;
        if (heardUs == dish::screen::kUnknownUs && nowUs > act->startedUs &&
            (nowUs - act->startedUs) >= 3'000'000ULL) {
            out.diagnosticKind = QStringLiteral("mediaBlocked");
        }
    }
    if (out.diagnosticKind.isEmpty() && act->hasLossSample && act->rollingLossPercent >= 5.0) {
        out.diagnosticKind = QStringLiteral("congestion");
    }
    if (out.diagnosticKind.isEmpty() && act->decoder != nullptr &&
        act->decoder->activeBackend() == source::screen::DecoderBackend::Software &&
        act->videoCodec != QLatin1String("h264")) {
        out.diagnosticKind = QStringLiteral("swDecode");
    }

    auto& in = out.telemetryInput;
    in.width = pic.width > 0U ? static_cast<int>(pic.width) : act->videoWidth;
    in.height = pic.height > 0U ? static_cast<int>(pic.height) : act->videoHeight;
    if (pic.fps10x > 0U) {
        in.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
    } else if (act->counters != nullptr) {
        const std::uint64_t shownFps =
            act->counters->shownPerSecond.load(std::memory_order_relaxed);
        in.fps = shownFps > 0ULL ? static_cast<int>(shownFps) : act->videoFps;
    } else {
        in.fps = act->videoFps;
    }
    in.codec = act->videoCodec.toStdString();
    in.captureStrategy = act->captureStrategy.toStdString();
    if (act->counters != nullptr) {
        const std::uint64_t latUs = act->counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            in.latencyUs = latUs;
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }
        const std::uint64_t rttUs = act->counters->roundTripUs.load(std::memory_order_relaxed);
        if (rttUs != dish::screen::kUnknownUs) { in.roundTripUs = rttUs; }
        in.bitsPerSecond = act->counters->bitsPerSecond.load(std::memory_order_relaxed);
    } else if (pic.width > 0U && pic.delayMs > 0U) {
        in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
    }
    if (act->decoderLink != nullptr) {
        const std::uint16_t dec10 = act->decoderLink->decode10us.load(std::memory_order_relaxed);
        if (dec10 > 0U) { in.decodeUs = static_cast<std::uint64_t>(dec10) * 10ULL; }
    }
    in.hasLossSample = act->hasLossSample;
    in.lossPercent = act->rollingLossPercent;
    const auto audioOn = dish::screen::effectiveAudioOn(snap);
    if (!out.hostSoundSupported) {
        in.audio = dish::screen::TelemetryAudioState::NoSound;
    } else if (out.userLocalSoundMuted || snap.audioRoute == dish::screen::AudioRoute::Off) {
        in.audio = dish::screen::TelemetryAudioState::Off;
    } else if (audioOn == dish::screen::PlaceOn::Self) {
        in.audio = dish::screen::TelemetryAudioState::On;
    } else {
        in.audio = dish::screen::TelemetryAudioState::Elsewhere;
    }
    return out;
}

} // namespace dish::composer
