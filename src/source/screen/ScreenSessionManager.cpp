// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenSessionManager.h"

#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Util/Hex.h"
#include "core/input/DesktopInputMap.h"
#include "core/library/FallbackArt.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/reducer/KeepAwake.h"
#include "core/screen/AppLibraryLogic.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "source/connection/WakeOnLanSender.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/moonlight/MoonlightSession.h"
#include "source/notification/DishNotifications.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/system/ThreadPriority.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMetaObject>
#include <QNetworkInterface>
#include <QSaveFile>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

namespace dish::source::screen {

namespace {

constexpr std::int64_t kClosingTimeoutMs = dish::screen::kCloseAppStillRunningTimeoutMs;
constexpr std::int64_t kTransientPillNoticeMs = dish::screen::kPlayBannerTransientMs;
constexpr std::int64_t kLocalEndingTtlMs = 10LL * 60LL * 1000LL;
constexpr std::uint64_t kViewerStallThresholdUs = 1'000'000ULL;
constexpr std::uint64_t kStallFetchThresholdUs = 5'000'000ULL;
constexpr int kHousekeepingIdleIntervalMs = 1'000;
constexpr int kHousekeepingActiveIntervalMs = 250;
constexpr int kStatsIntervalMs = 500; // D-96: 2 Hz telemetry HUD cadence
constexpr std::uint32_t kDefaultMaxFrameBytes = 2U * 1024U * 1024U;

QString detectLinkTypeForPeer(const QString& peerIp) {
    const auto peer = makeIpv4Peer(peerIp.toStdString(), proto::kDefaultScreenPort);
    if (!peer.has_value()) { return QStringLiteral("wifi"); }

    const int probeSock = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    if (probeSock < 0) { return QStringLiteral("wifi"); }
    QHostAddress localAddr;
    if (::connect(probeSock, reinterpret_cast<const sockaddr*>(&*peer), sizeof(*peer)) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        if (::getsockname(probeSock, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            localAddr = QHostAddress(ntohl(local.sin_addr.s_addr));
        }
    }
    ::close(probeSock);
    if (localAddr.isNull()) { return QStringLiteral("wifi"); }

    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& iface : ifaces) {
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip() != localAddr) { continue; }
            const bool hasWirelessDir =
                QDir(QStringLiteral("/sys/class/net/%1/wireless").arg(iface.name())).exists();
            if (hasWirelessDir || iface.type() == QNetworkInterface::Wifi) {
                return QStringLiteral("wifi");
            }
            if (iface.type() == QNetworkInterface::Ethernet) { return QStringLiteral("ethernet"); }
            return QStringLiteral("wifi");
        }
    }
    return QStringLiteral("wifi");
}

QString pillSoundActionString(dish::screen::PlayPillSoundAction action) {
    switch (action) {
    case dish::screen::PlayPillSoundAction::None:
        return QStringLiteral("none");
    case dish::screen::PlayPillSoundAction::Mute:
        return QStringLiteral("mute");
    case dish::screen::PlayPillSoundAction::Unmute:
        return QStringLiteral("unmute");
    case dish::screen::PlayPillSoundAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case dish::screen::PlayPillSoundAction::SoundHere:
        return QStringLiteral("soundHere");
    case dish::screen::PlayPillSoundAction::SoundNotSupported:
        return QStringLiteral("soundNotSupported");
    }
    return QStringLiteral("none");
}

QString pipelineDisplayToken(dish::screen::PipelineDisplayKind kind) {
    switch (kind) {
    case dish::screen::PipelineDisplayKind::VirtualDisplay:
        return QStringLiteral("virtualDisplay");
    case dish::screen::PipelineDisplayKind::PhysicalMonitor:
        return QStringLiteral("physicalMonitor");
    case dish::screen::PipelineDisplayKind::Unknown:
        break;
    }
    return {};
}

QString pipelineDynamicRangeToken(dish::screen::PipelineDynamicRange range) {
    switch (range) {
    case dish::screen::PipelineDynamicRange::Hdr10:
        return QStringLiteral("hdr10");
    case dish::screen::PipelineDynamicRange::Sdr:
        return QStringLiteral("sdr");
    case dish::screen::PipelineDynamicRange::Unknown:
        break;
    }
    return {};
}

QString pipelineSoundToken(dish::screen::PipelineSoundKind kind) {
    switch (kind) {
    case dish::screen::PipelineSoundKind::VirtualSound:
        return QStringLiteral("virtualSound");
    case dish::screen::PipelineSoundKind::SharedSpeakers:
        return QStringLiteral("sharedSpeakers");
    case dish::screen::PipelineSoundKind::Unknown:
        break;
    }
    return {};
}

constexpr std::int64_t kReconfigureSafetyTimeoutMs = 6'000LL;
constexpr int kMaxEagerArtPrefetch = 24;

dish::screen::LibraryItemKey libraryKeyForSatellite(const models::ScreenAppDto& app,
                                                    const QString& localizedName,
                                                    bool hasCustomSettings) {
    dish::screen::LibraryItemKey k;
    k.id = app.id.toStdString();
    k.name = localizedName.toStdString();
    k.sortTitle = app.sortTitle.toStdString();
    k.kind = app.kind.toStdString();
    k.category = app.category.toStdString();
    k.source = app.source.toStdString();
    k.installed = app.installed;
    k.running =
        app.running && app.kind != QLatin1String("desktop") && app.id != QLatin1String("desktop");
    k.favorite = app.favorite;
    k.hidden = app.hidden;
    k.hasCustomSettings = hasCustomSettings;
    k.lastPlayed = app.lastPlayed;
    k.playtimeMinutes = app.playtimeMinutes;
    k.sizeOnDiskBytes = app.sizeOnDiskBytes;
    return k;
}

moonrtsp::StreamConfig buildMoonlightStreamConfig(const dish::screen::ResolvedStreamSettings& r,
                                                  const VideoCapabilities& videoCaps) {
    moonrtsp::StreamConfig cfg;
    cfg.width = r.resolvedWidth;
    cfg.height = r.resolvedHeight;
    cfg.fps = r.resolvedFps;
    cfg.bitrateKbps = r.resolvedMoonlightBitrateKbps;
    cfg.packetSize = 1392;
    cfg.audioChannels = r.resolvedAudioChannels;
    if (r.effective.codec == dish::screen::CodecPreference::H264) {
        cfg.bitStreamFormat = 0;
    } else if (r.effective.codec == dish::screen::CodecPreference::Hevc) {
        cfg.bitStreamFormat = 1;
    } else if (r.effective.codec == dish::screen::CodecPreference::Av1) {
        cfg.bitStreamFormat = 2;
    } else {
        cfg.bitStreamFormat = videoCaps.supports(VideoCodecId::Av1)    ? 2
                              : videoCaps.supports(VideoCodecId::Hevc) ? 1
                                                                       : 0;
    }
    cfg.hdr10 = r.resolvedHdr10;
    const bool clientChroma444 = std::any_of(videoCaps.codecs.begin(), videoCaps.codecs.end(),
                                             [](const ProbedVideoCodec& c) { return c.chroma444; });
    cfg.chroma444 =
        clientChroma444 && r.effective.chroma == dish::screen::ChromaSubsampling::Yuv444;
    if (r.effective.displayStrategy == dish::screen::DisplayStrategyPreference::VirtualDisplay) {
        cfg.virtualDisplayOverride = true;
    } else if (r.effective.displayStrategy ==
               dish::screen::DisplayStrategyPreference::PhysicalMonitor) {
        cfg.virtualDisplayOverride = false;
    }
    return cfg;
}

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString uiAcceptLanguage() {
    const QString bcp47 = QLocale().bcp47Name();
    return bcp47.isEmpty() ? QStringLiteral("en") : bcp47;
}

QString statusToneString(dish::screen::PlayStatusTone tone) {
    switch (tone) {
    case dish::screen::PlayStatusTone::Success:
        return QStringLiteral("success");
    case dish::screen::PlayStatusTone::Primary:
        return QStringLiteral("primary");
    case dish::screen::PlayStatusTone::Warning:
        return QStringLiteral("warning");
    case dish::screen::PlayStatusTone::Error:
        return QStringLiteral("error");
    case dish::screen::PlayStatusTone::OnSurface:
        return QStringLiteral("success");
    case dish::screen::PlayStatusTone::Muted:
        return QStringLiteral("muted");
    }
    return QStringLiteral("muted");
}

QString appKindGlyph(const QString& kind, const QString& id) {
    if (kind == QLatin1String("desktop") || id == QLatin1String("desktop")) {
        return QStringLiteral("app-desktop");
    }
    if (kind == QLatin1String("bigPicture") || kind == QLatin1String("steamBigPicture")) {
        return QStringLiteral("app-big-picture");
    }
    if (kind == QLatin1String("library") || kind == QLatin1String("playnite")) {
        return QStringLiteral("app-library");
    }
    return QStringLiteral("app");
}

QString localizedAppName(const models::ScreenAppDto& app) {
    if (app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop")) {
        return ScreenSessionManager::tr("Desktop");
    }
    if (!app.name.isEmpty()) { return app.name; }
    return app.id;
}

bool isDesktopApp(const models::ScreenAppDto& app) {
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

ScreenSessionManager::ActiveStream::~ActiveStream() {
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

ScreenSessionManager::ScreenSessionManager(net::WifiConnectionManager* wifi,
                                           DishNotifications* notifications,
                                           PriorityRequester* priority, HostHooks hooks,
                                           QObject* parent, moon::MoonlightManager* moonlight,
                                           StreamQuickSettingsStore* quickSettings)
    : QObject(parent), wifi_(wifi), notifications_(notifications), priority_(priority),
      moonlight_(moonlight), quickSettingsStore_(quickSettings), hooks_(std::move(hooks)),
      artCache_(std::make_shared<AppArtCache>()), videoCaps_(probeVideoCapabilities()),
      mediaSockFd_(openMediaSocket()), frameNotifyFd_(openWakeFd()),
      mpris_(ScreenMpris::Callbacks{
                 [this] {
                     const QString target =
                         !pausedSoundConnectionId_.isEmpty()
                             ? pausedSoundConnectionId_
                             : (activeStream_ != nullptr ? activeStream_->connectionId : QString());
                     if (!target.isEmpty()) { setSoundRoute(target, QStringLiteral("self")); }
                 },
                 [this] {
                     if (activeStream_ != nullptr && !activeStream_->hasVideo &&
                         activeStream_->hasAudio) {
                         const QString connId = activeStream_->connectionId;
                         pausedSoundConnectionId_ = connId;
                         const auto snap = buildSnapshot(connId);
                         sendSparseWrite(connId,
                                         dish::screen::screenWriteFor(
                                             dish::screen::PlayAct::SystemStoppedSound, snap),
                                         /*soundOnlyAct=*/false);
                         mpris_.setState(MprisSoundState::Paused);
                     }
                 },
                 [this] {
                     if (hooks_.raiseWindow) { hooks_.raiseWindow(); }
                 },
             },
             this) {
    if (frameNotifyFd_ >= 0) {
        frameExchange_.setNotifyEventFd(frameNotifyFd_);
        frameNotifier_ =
            std::make_unique<QSocketNotifier>(frameNotifyFd_, QSocketNotifier::Read, this);
        QObject::connect(frameNotifier_.get(), &QSocketNotifier::activated, this,
                         &ScreenSessionManager::onFrameEventReadable);
    }

    if (wifi_ != nullptr) {
        QObject::connect(wifi_, &net::WifiConnectionManager::screenEpochChanged, this,
                         &ScreenSessionManager::onScreenEpochChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenGrantChanged, this,
                         [this](const QString&) { onPoolChanged(); });
        QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this,
                         &ScreenSessionManager::onPoolChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::connectionIdMigrated, this,
                         &ScreenSessionManager::onConnectionMigrated);
    }
    if (moonlight_ != nullptr) {
        QObject::connect(moonlight_, &moon::MoonlightManager::rowsChanged, this, [this] {
            if (!activeMoonlightHostUuid_.isEmpty() &&
                moonlight_->activePlayHostUuid() != activeMoonlightHostUuid_) {
                activeMoonlightHostUuid_.clear();
                activeMoonlightAppId_.clear();
                activeMoonlightAppName_.clear();
                frameExchange_.clear();
            }
            Q_EMIT stateChanged();
        });
        QObject::connect(
            moonlight_, &moon::MoonlightManager::appsChanged, this, [this](const QString& uuid) {
                if (moonlight_ != nullptr && !uuid.isEmpty()) {
                    const auto list = moonlight_->apps(uuid);
                    const int limit =
                        std::min<int>(static_cast<int>(list.size()), kMaxEagerArtPrefetch);
                    for (int i = 0; i < limit; ++i) {
                        requestAppArt(uuid, list[i].id, QStringLiteral("cover"));
                    }
                }
                Q_EMIT stateChanged();
            });
        QObject::connect(moonlight_, &moon::MoonlightManager::playHdrModeChanged, this,
                         [this](const QString& uuid, bool) {
                             if (uuid == activeMoonlightHostUuid_) { Q_EMIT stateChanged(); }
                         });
        QObject::connect(moonlight_, &moon::MoonlightManager::playReconfigureFinished, this,
                         [this](const QString& uuid, bool ok) {
                             if (uuid != activeMoonlightHostUuid_) { return; }
                             reconfigureStatus_.clear();
                             reconfigureStartedMs_ = 0;
                             if (!ok) {
                                 reconfigureNotice_ = tr("Restart stream to apply.");
                                 reconfigureNoticeUntilMs_ = steadyNowMs() + kTransientPillNoticeMs;
                             }
                             Q_EMIT stateChanged();
                         });
    }

    if (auto* guiApp = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        QObject::connect(guiApp, &QGuiApplication::screenAdded, this, [this](QScreen* scr) {
            hookScreenSignals(scr);
            onDisplayTopologyChanged();
        });
        QObject::connect(guiApp, &QGuiApplication::screenRemoved, this, [this](QScreen* scr) {
            if (activePlayScreen_.data() == scr) { activePlayScreen_.clear(); }
            onDisplayTopologyChanged();
        });
        QObject::connect(guiApp, &QGuiApplication::primaryScreenChanged, this,
                         [this](QScreen* scr) {
                             hookScreenSignals(scr);
                             onDisplayTopologyChanged();
                         });
        for (QScreen* scr : QGuiApplication::screens()) { hookScreenSignals(scr); }
    }

    housekeepingTimer_.setInterval(kHousekeepingIdleIntervalMs);
    QObject::connect(&housekeepingTimer_, &QTimer::timeout, this,
                     &ScreenSessionManager::onHousekeepingTick);
    housekeepingTimer_.start();

    statsTimer_.setInterval(kStatsIntervalMs);
    QObject::connect(&statsTimer_, &QTimer::timeout, this, &ScreenSessionManager::onStatsTick);
    statsTimer_.start();

    artNotifyTimer_.setSingleShot(true);
    artNotifyTimer_.setInterval(32);
    QObject::connect(&artNotifyTimer_, &QTimer::timeout, this,
                     &ScreenSessionManager::flushPendingArtReady);
}

ScreenSessionManager::~ScreenSessionManager() {
    shutdown();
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

bool ScreenSessionManager::shutdown(std::function<void()> onDispatchedDone) {
    QString connId;
    models::ScreenWriteRequest stopReq;
    if (isMoonlightPlayOpen()) {
        activeMoonlightHostUuid_.clear();
        activeMoonlightAppId_.clear();
        activeMoonlightAppName_.clear();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        frameExchange_.clear();
    }
    sleepResumeActive_ = false;
    sleepResumeConnId_.clear();
    sleepResumeAppId_.clear();
    sleepResumeWasMoonlight_ = false;
    frameExchange_.cursorMailbox().clear();
    lastSyncedCursorVer_ = 0U;
    if (activeStream_ != nullptr) {
        connId = activeStream_->connectionId;
        const bool hadVideo = activeStream_->hasVideo;
        const bool hadAudio = activeStream_->hasAudio;
        stopActiveStream(true);
        if (hadVideo) { stopReq.video = QStringLiteral("none"); }
        if (hadAudio && !hadVideo) { stopReq.audio = QStringLiteral("none"); }
    }
    pausedSoundConnectionId_.clear();
    pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    pendingSoundEndAtMs_ = 0;
    mpris_.setState(MprisSoundState::Unregistered);
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    updateHousekeepingCadence();
    if (wifi_ != nullptr && !connId.isEmpty() &&
        (stopReq.video.has_value() || stopReq.audio.has_value())) {
        wifi_->writeScreen(connId, stopReq, uiAcceptLanguage(),
                           [cb = std::move(onDispatchedDone)](const models::ScreenResponse&) {
                               if (cb) { cb(); }
                           });
        return true;
    }
    if (onDispatchedDone) { onDispatchedDone(); }
    return false;
}

bool ScreenSessionManager::isMoonlightPlayOpen() const noexcept {
    return !activeMoonlightHostUuid_.isEmpty() && moonlight_ != nullptr &&
           moonlight_->activePlayHostUuid() == activeMoonlightHostUuid_;
}

bool ScreenSessionManager::playSurfaceOpen() const noexcept {
    return isSatellitePlayOpen() || isMoonlightPlayOpen() || sleepResumeActive_;
}

bool ScreenSessionManager::hasActiveScreenOrSound() const noexcept {
    return playSurfaceOpen() || (activeStream_ != nullptr && activeStream_->hasAudio) ||
           !pausedSoundConnectionId_.isEmpty();
}

QString ScreenSessionManager::playSurfaceConnectionId() const {
    if (activeStream_ != nullptr && activeStream_->hasVideo) { return activeStream_->connectionId; }
    if (isMoonlightPlayOpen()) { return activeMoonlightHostUuid_; }
    if (sleepResumeActive_) { return sleepResumeConnId_; }
    return {};
}

QString ScreenSessionManager::playSurfaceTitle() const {
    if (isMoonlightPlayOpen()) {
        QString pcName = activeMoonlightHostUuid_;
        if (const auto row = moonlight_->row(activeMoonlightHostUuid_)) { pcName = row->name; }
        return !activeMoonlightAppName_.isEmpty()
                   ? QStringLiteral("%1 · %2").arg(activeMoonlightAppName_, pcName)
                   : pcName;
    }
    if (sleepResumeActive_ && !sleepResumeConnId_.isEmpty()) {
        return pcDisplayName(sleepResumeConnId_);
    }
    if (activeStream_ == nullptr || !activeStream_->hasVideo) { return {}; }
    QString pcName = pcDisplayName(activeStream_->connectionId);
    const auto it = records_.constFind(activeStream_->connectionId);
    if (it != records_.constEnd() && it->hasScreenState) {
        const auto& activeApp = it->lastState.app;
        if (activeApp.has_value()) {
            const QString activeAppId = activeApp->id;
            for (const auto& app : it->lastState.apps) {
                if (app.id == activeAppId) {
                    return QStringLiteral("%1 · %2").arg(localizedAppName(app), pcName);
                }
            }
            if (activeAppId == QLatin1String("desktop")) {
                return QStringLiteral("%1 · %2").arg(tr("Desktop"), pcName);
            }
        }
    }
    return pcName;
}

QString ScreenSessionManager::playSurfaceStatus() const {
    if (!playSurfaceOpen()) { return {}; }
    const QVariantMap ws = playWindowState();
    dish::screen::PlayPillInputs in;
    in.appStarting = ws.value(QStringLiteral("appStarting")).toBool();
    in.hasFirstFrame = ws.value(QStringLiteral("hasFirstFrame")).toBool();
    in.viewerStalled = ws.value(QStringLiteral("viewerStalled")).toBool();
    in.cannotCapture = ws.value(QStringLiteral("cannotCapture")).toBool();
    in.closingApp = ws.value(QStringLiteral("closingApp")).toBool();
    in.stillRunningTransient = ws.value(QStringLiteral("stillRunningTransient")).toBool();
    in.soundFailedTransient = ws.value(QStringLiteral("soundFailedTransient")).toBool();
    in.soundOffTransient = ws.value(QStringLiteral("soundOffTransient")).toBool();
    switch (dish::screen::playPillStatusFor(in)) {
    case dish::screen::PlayPillStatus::Starting:
        return tr("Starting…");
    case dish::screen::PlayPillStatus::StoppedResponding:
        return tr("Stopped responding");
    case dish::screen::PlayPillStatus::ScreenNotAvailable:
        return tr("Screen not available");
    case dish::screen::PlayPillStatus::Closing:
        return tr("Closing…");
    case dish::screen::PlayPillStatus::StillRunning: {
        const QString name = ws.value(QStringLiteral("stillRunningAppName")).toString();
        return !name.isEmpty() ? tr("%1 is still running.").arg(name) : tr("Still running");
    }
    case dish::screen::PlayPillStatus::CouldNotPlaySound:
        return tr("Couldn’t play the sound");
    case dish::screen::PlayPillStatus::SoundOff:
        return tr("Sound off");
    case dish::screen::PlayPillStatus::Idle:
        return {};
    }
    return {};
}

QString ScreenSessionManager::playSurfaceStats() const {
    if (!playSurfaceOpen()) { return {}; }
    const PictureStats s = frameExchange_.stats();
    if (s.width == 0U || s.height == 0U) { return {}; }
    const int roundedFps = static_cast<int>((s.fps10x + 5U) / 10U);
    std::uint32_t delayMs = s.delayMs;
    if (activeStream_ != nullptr && activeStream_->counters != nullptr) {
        const std::uint64_t latUs =
            activeStream_->counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            delayMs = static_cast<std::uint32_t>((latUs + 500ULL) / 1'000ULL);
        }
    }
    return tr("%1 × %2 · %3 fps · %4 ms").arg(s.width).arg(s.height).arg(roundedFps).arg(delayMs);
}

QVariantMap ScreenSessionManager::playTelemetryState() const {
    QVariantMap out;
    if (!playSurfaceOpen()) { return out; }

    const PictureStats pic = frameExchange_.stats();
    dish::screen::TelemetryHudInput in;

    if (sleepResumeActive_) {
        in.width = static_cast<int>(pic.width);
        in.height = static_cast<int>(pic.height);
        in.fps = pic.fps10x > 0U ? static_cast<int>((pic.fps10x + 5U) / 10U) : 0;
        in.audio = dish::screen::TelemetryAudioState::Off;
    } else if (isMoonlightPlayOpen()) {
        in.width = static_cast<int>(pic.width);
        in.height = static_cast<int>(pic.height);
        const dish::screen::ViewerCounters* mc =
            moonlight_ != nullptr ? moonlight_->activePlayCounters() : nullptr;
        if (pic.fps10x > 0U) {
            in.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
        } else if (mc != nullptr) {
            in.fps = static_cast<int>(mc->shownPerSecond.load(std::memory_order_relaxed));
        }
        in.codec = "moonlight";
        if (mc != nullptr) {
            const std::uint64_t latUs = mc->latencyUs.load(std::memory_order_relaxed);
            if (latUs != dish::screen::kUnknownUs) {
                in.latencyUs = latUs;
            } else if (pic.width > 0U && pic.delayMs > 0U) {
                in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
            }
            const std::uint64_t rttUs = mc->roundTripUs.load(std::memory_order_relaxed);
            if (rttUs != dish::screen::kUnknownUs) { in.roundTripUs = rttUs; }
            in.bitsPerSecond = mc->bitsPerSecond.load(std::memory_order_relaxed);
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }
        in.audio = dish::screen::TelemetryAudioState::On;
    } else {
        if (!isSatellitePlayOpen()) { return out; }
        const QString connId = activeStream_->connectionId;
        const auto snap = buildSnapshot(connId);

        in.width = pic.width > 0U ? static_cast<int>(pic.width) : activeStream_->videoWidth;
        in.height = pic.height > 0U ? static_cast<int>(pic.height) : activeStream_->videoHeight;
        if (pic.fps10x > 0U) {
            in.fps = static_cast<int>((pic.fps10x + 5U) / 10U);
        } else if (activeStream_->counters != nullptr) {
            const std::uint64_t shownFps =
                activeStream_->counters->shownPerSecond.load(std::memory_order_relaxed);
            in.fps = shownFps > 0ULL ? static_cast<int>(shownFps) : activeStream_->videoFps;
        } else {
            in.fps = activeStream_->videoFps;
        }
        in.codec = activeStream_->videoCodec.toStdString();
        in.captureStrategy = activeStream_->captureStrategy.toStdString();

        if (activeStream_->counters != nullptr) {
            const std::uint64_t latUs =
                activeStream_->counters->latencyUs.load(std::memory_order_relaxed);
            if (latUs != dish::screen::kUnknownUs) {
                in.latencyUs = latUs;
            } else if (pic.width > 0U && pic.delayMs > 0U) {
                in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
            }
            const std::uint64_t rttUs =
                activeStream_->counters->roundTripUs.load(std::memory_order_relaxed);
            if (rttUs != dish::screen::kUnknownUs) { in.roundTripUs = rttUs; }
            in.bitsPerSecond =
                activeStream_->counters->bitsPerSecond.load(std::memory_order_relaxed);
        } else if (pic.width > 0U && pic.delayMs > 0U) {
            in.latencyUs = static_cast<std::uint64_t>(pic.delayMs) * 1'000ULL;
        }

        if (activeStream_->decoderLink != nullptr) {
            const std::uint16_t dec10 =
                activeStream_->decoderLink->decode10us.load(std::memory_order_relaxed);
            if (dec10 > 0U) { in.decodeUs = static_cast<std::uint64_t>(dec10) * 10ULL; }
        }

        in.hasLossSample = activeStream_->hasLossSample;
        in.lossPercent = activeStream_->rollingLossPercent;

        const bool soundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
        const auto audioOn = dish::screen::effectiveAudioOn(snap);
        if (!soundSupported) {
            in.audio = dish::screen::TelemetryAudioState::NoSound;
        } else if (userLocalSoundMuted_ || snap.audioRoute == dish::screen::AudioRoute::Off) {
            in.audio = dish::screen::TelemetryAudioState::Off;
        } else if (audioOn == dish::screen::PlaceOn::Self) {
            in.audio = dish::screen::TelemetryAudioState::On;
        } else {
            in.audio = dish::screen::TelemetryAudioState::Elsewhere;
        }
        if (activeStream_->audio != nullptr) {
            out.insert(QStringLiteral("soundPlaying"), activeStream_->audio->isPlaying());
            out.insert(QStringLiteral("soundBackend"), QString::fromLatin1(audioOutputBackendName(
                                                           activeStream_->audio->backend())));
            out.insert(QStringLiteral("soundWaitingFrames"),
                       static_cast<int>(activeStream_->audio->waitingFrames()));
            out.insert(QStringLiteral("soundWantedFrames"),
                       static_cast<int>(activeStream_->audio->wantedFrames()));
            out.insert(QStringLiteral("soundUnderruns"),
                       static_cast<int>(activeStream_->audio->underruns()));
        }
    }

    const dish::screen::TelemetryHudLines lines = dish::screen::formatTelemetryHud(in);
    const QString l1 = QString::fromStdString(lines.resolutionFps);
    const QString l2 = QString::fromStdString(lines.codecStrategy);
    const QString l3 = QString::fromStdString(lines.latency);
    const QString l4 = QString::fromStdString(lines.bitrateLossAudio);
    out.insert(QStringLiteral("line1"), l1);
    out.insert(QStringLiteral("line2"), l2);
    out.insert(QStringLiteral("line3"), l3);
    out.insert(QStringLiteral("line4"), l4);
    out.insert(QStringLiteral("telemetryLine1"), l1);
    out.insert(QStringLiteral("telemetryLine2"), l2);
    out.insert(QStringLiteral("telemetryLine3"), l3);
    out.insert(QStringLiteral("telemetryLine4"), l4);
    return out;
}

QVariantMap ScreenSessionManager::playWindowState() const {
    QVariantMap out;
    const bool open = playSurfaceOpen();
    out.insert(QStringLiteral("open"), open);
    if (!open) { return out; }

    if (sleepResumeActive_) {
        out.insert(QStringLiteral("pcId"), sleepResumeConnId_);
        out.insert(QStringLiteral("pcLabel"), pcDisplayName(sleepResumeConnId_));
        out.insert(QStringLiteral("title"), playSurfaceTitle());
        out.insert(QStringLiteral("appId"), sleepResumeAppId_);
        out.insert(QStringLiteral("reconnecting"), true);
        out.insert(QStringLiteral("inputMode"), playInputMode_);
        out.insert(QStringLiteral("isMoonlight"), sleepResumeWasMoonlight_);
        out.insert(QStringLiteral("soundAction"), QStringLiteral("none"));
        out.insert(QStringLiteral("pillSoundAction"), QStringLiteral("none"));
        out.insert(QStringLiteral("showCloseApp"), false);
        return out;
    }

    if (isMoonlightPlayOpen()) {
        QString pcName = activeMoonlightHostUuid_;
        if (const auto row = moonlight_->row(activeMoonlightHostUuid_)) { pcName = row->name; }
        out.insert(QStringLiteral("pcId"), activeMoonlightHostUuid_);
        out.insert(QStringLiteral("pcLabel"), pcName);
        out.insert(QStringLiteral("appId"), activeMoonlightAppId_);
        out.insert(QStringLiteral("appName"), activeMoonlightAppName_);
        out.insert(QStringLiteral("title"), playSurfaceTitle());
        out.insert(QStringLiteral("hasFirstFrame"), frameExchange_.frameCount() > 0ULL);
        out.insert(QStringLiteral("reconnecting"), false);
        out.insert(QStringLiteral("isMoonlight"), true);
        out.insert(QStringLiteral("inputMode"), playInputMode_);
        out.insert(QStringLiteral("soundAction"),
                   userLocalSoundMuted_ ? QStringLiteral("unmute") : QStringLiteral("mute"));
        out.insert(QStringLiteral("pillSoundAction"),
                   userLocalSoundMuted_ ? QStringLiteral("unmute") : QStringLiteral("mute"));
        out.insert(QStringLiteral("soundMuted"), userLocalSoundMuted_);
        out.insert(QStringLiteral("soundElsewhere"), false);
        out.insert(QStringLiteral("mutedLocally"), userLocalSoundMuted_);
        out.insert(QStringLiteral("userLocalSoundMuted"), userLocalSoundMuted_);
        out.insert(QStringLiteral("pictureFigures"), playSurfaceStats());
        out.insert(QStringLiteral("showCloseApp"), true);
        const bool mlHdr = moonlight_ != nullptr && moonlight_->activePlayHdr10();
        const moonwire::HdrMetadata mlMeta =
            moonlight_ != nullptr ? moonlight_->activePlayHdrMetadata() : moonwire::HdrMetadata{};
        out.insert(QStringLiteral("hdrActive"), mlHdr);
        out.insert(QStringLiteral("hdrMaxLuminanceNits"),
                   static_cast<int>(mlMeta.maxDisplayLuminance));
        out.insert(QStringLiteral("hdrMinLuminanceTenThousandths"),
                   static_cast<int>(mlMeta.minDisplayLuminance));
        out.insert(QStringLiteral("hdrMaxCll"), static_cast<int>(mlMeta.maxContentLightLevel));
        out.insert(QStringLiteral("hdrMaxFall"),
                   static_cast<int>(mlMeta.maxFrameAverageLightLevel));
        out.insert(QStringLiteral("reconfigureStatus"),
                   !reconfigureStatus_.isEmpty()
                       ? reconfigureStatus_
                       : ((moonlight_ != nullptr && moonlight_->activePlayReconfiguring())
                              ? QStringLiteral("switching")
                              : QString()));
        out.insert(QStringLiteral("reconfigureNotice"), reconfigureNotice_);
        out.insert(QStringLiteral("diagnosticKind"), QString());
        out.insert(QStringLiteral("diagnosticToken"), QString());
        out.insert(QStringLiteral("switchApps"), allAppsFor(activeMoonlightHostUuid_));
        const QVariantMap hud = playTelemetryState();
        out.insert(QStringLiteral("telemetryLine1"), hud.value(QStringLiteral("telemetryLine1")));
        out.insert(QStringLiteral("telemetryLine2"), hud.value(QStringLiteral("telemetryLine2")));
        out.insert(QStringLiteral("telemetryLine3"), hud.value(QStringLiteral("telemetryLine3")));
        out.insert(QStringLiteral("telemetryLine4"), hud.value(QStringLiteral("telemetryLine4")));
        return out;
    }

    if (!isSatellitePlayOpen()) { return out; }
    const QString connId = activeStream_->connectionId;
    const QString pcName = pcDisplayName(connId);
    const auto it = records_.constFind(connId);
    const auto snap = buildSnapshot(connId);
    const std::int64_t now = steadyNowMs();

    QString appId;
    QString appKind;
    QString appName;
    bool appStarting = false;
    bool isDesktop = true;
    if (it != records_.constEnd() && it->hasScreenState) {
        if (const auto& activeApp = it->lastState.app; activeApp.has_value()) {
            appId = activeApp->id;
            appStarting = activeApp->state == QLatin1String("starting");
            for (const auto& app : it->lastState.apps) {
                if (app.id == appId) {
                    appKind = app.kind;
                    appName = localizedAppName(app);
                    isDesktop = isDesktopApp(app);
                    break;
                }
            }
            if (appName.isEmpty() && appId == QLatin1String("desktop")) {
                appKind = QStringLiteral("desktop");
                appName = tr("Desktop");
                isDesktop = true;
            }
        }
    }

    const QString title =
        !appName.isEmpty() ? QStringLiteral("%1 · %2").arg(appName, pcName) : pcName;
    const PcRecord* rec = it != records_.constEnd() ? &(*it) : nullptr;
    const bool closingApp = rec != nullptr && rec->closingAppId.has_value() && !appId.isEmpty() &&
                            rec->closingAppId.value_or(QString()) == appId;
    const bool appStillRunning = rec != nullptr && rec->stillRunningAppId.has_value();
    const QString stillRunningId =
        appStillRunning ? rec->stillRunningAppId.value_or(QString()) : QString();
    const QString stillRunningName =
        appStillRunning ? (!rec->stillRunningAppName.isEmpty() ? rec->stillRunningAppName : appName)
                        : QString();
    const bool stillRunningTransient =
        appStillRunning || (rec != nullptr && rec->stillRunningUntilMs > now);
    const bool soundFailedTransient = rec != nullptr && rec->soundFailedUntilMs > now;
    const bool soundOffTransient = rec != nullptr && rec->soundOffUntilMs > now;
    const bool faltering = snap.connection == dish::screen::PcConnectionIssue::Faltering;
    const bool mutedLocally = rec != nullptr && rec->mutedLocally;
    const auto soundAction = dish::screen::playPillSoundActionFor(snap, mutedLocally);
    const QString soundActionStr = pillSoundActionString(soundAction);
    const QVariantMap hud = playTelemetryState();

    out.insert(QStringLiteral("pcId"), connId);
    out.insert(QStringLiteral("pcLabel"), pcName);
    out.insert(QStringLiteral("appId"), appId);
    out.insert(QStringLiteral("appKind"), appKind);
    out.insert(QStringLiteral("appName"), appName);
    out.insert(QStringLiteral("title"), title);
    out.insert(QStringLiteral("appStarting"), appStarting);
    out.insert(QStringLiteral("hasFirstFrame"), frameExchange_.frameCount() > 0ULL);
    out.insert(QStringLiteral("viewerStalled"), viewerStalled_ || faltering);
    out.insert(QStringLiteral("cannotCapture"), cannotCapture_);
    out.insert(QStringLiteral("closingApp"), closingApp);
    out.insert(QStringLiteral("appStillRunning"), appStillRunning);
    out.insert(QStringLiteral("stillRunningAppId"), stillRunningId);
    out.insert(QStringLiteral("stillRunningAppName"), stillRunningName);
    out.insert(QStringLiteral("stillRunningTransient"), stillRunningTransient);
    out.insert(QStringLiteral("soundFailedTransient"), soundFailedTransient);
    out.insert(QStringLiteral("soundOffTransient"), soundOffTransient);
    const bool soundElsewhere = soundAction == dish::screen::PlayPillSoundAction::SoundWithScreen ||
                                soundAction == dish::screen::PlayPillSoundAction::SoundHere;
    const bool hostSoundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    const bool audioReceiving = activeStream_->hasAudio && activeStream_->audio != nullptr;
    int soundChannels = activeStream_->audioChannels;
    int soundBitrateKbps = 0;
    QString soundStrategyActive;
    bool soundStrategyLockedByHost = false;
    double hostSoundPeriodMs = 0.0;
    QString audioPlace;
    QString audioCastName;
    QString audioRouteStr = QStringLiteral("picture");
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(connId); conn != nullptr) {
            if (const auto& optCaps = conn->lastCapabilities(); optCaps.has_value()) {
                const auto& snd = optCaps->hostSoundDetail;
                soundStrategyActive = snd.strategyActive;
                hostSoundPeriodMs = snd.periodMs;
                const QString cfg = snd.strategyConfigured.trimmed();
                soundStrategyLockedByHost =
                    !cfg.isEmpty() && cfg.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0;
            }
        }
    }
    if (rec != nullptr && rec->hasScreenState) {
        const auto& st = rec->lastState;
        audioPlace = st.audio.on;
        audioCastName = st.audio.name;
        if (!st.audio.route.isEmpty()) { audioRouteStr = st.audio.route; }
        if (st.stream.has_value()) {
            if (st.stream->audio.has_value()) {
                const auto& aud = *st.stream->audio;
                if (soundChannels <= 0 && aud.channels > 0) { soundChannels = aud.channels; }
                if (aud.bitrateKbps > 0) { soundBitrateKbps = aud.bitrateKbps; }
                if (!aud.soundStrategy.isEmpty()) { soundStrategyActive = aud.soundStrategy; }
            }
            if (st.stream->telemetry.has_value() &&
                !st.stream->telemetry->soundStrategyActive.isEmpty()) {
                soundStrategyActive = st.stream->telemetry->soundStrategyActive;
            }
        }
    }
    const int effChannels = soundChannels > 0 ? soundChannels : 2;
    if (soundBitrateKbps <= 0) {
        soundBitrateKbps =
            effChannels >= 8 ? 320 : (effChannels >= 6 ? 256 : (effChannels == 1 ? 80 : 128));
    }
    out.insert(QStringLiteral("mutedLocally"), mutedLocally || userLocalSoundMuted_);
    out.insert(QStringLiteral("userLocalSoundMuted"), userLocalSoundMuted_);
    out.insert(QStringLiteral("soundMuted"), mutedLocally || userLocalSoundMuted_);
    out.insert(QStringLiteral("soundElsewhere"), soundElsewhere);
    out.insert(QStringLiteral("hostSoundSupported"), hostSoundSupported);
    out.insert(QStringLiteral("audioReceiving"), audioReceiving);
    out.insert(QStringLiteral("soundPlaying"), audioReceiving && activeStream_->audio->isPlaying());
    out.insert(QStringLiteral("soundBackend"),
               audioReceiving
                   ? QString::fromLatin1(audioOutputBackendName(activeStream_->audio->backend()))
                   : QString());
    out.insert(QStringLiteral("soundChannels"), soundChannels);
    out.insert(QStringLiteral("soundBitrateKbps"), soundBitrateKbps);
    out.insert(QStringLiteral("soundStrategyActive"), soundStrategyActive);
    out.insert(QStringLiteral("soundStrategyLockedByHost"), soundStrategyLockedByHost);
    out.insert(QStringLiteral("hostSoundPeriodMs"), hostSoundPeriodMs);
    out.insert(QStringLiteral("soundWaitingFrames"),
               audioReceiving ? static_cast<int>(activeStream_->audio->waitingFrames()) : 0);
    out.insert(QStringLiteral("soundWantedFrames"),
               audioReceiving ? static_cast<int>(activeStream_->audio->wantedFrames()) : 0);
    out.insert(QStringLiteral("soundUnderruns"),
               audioReceiving ? static_cast<int>(activeStream_->audio->underruns()) : 0);
    out.insert(QStringLiteral("audioPlace"), audioPlace);
    out.insert(QStringLiteral("audioCastName"), audioCastName);
    out.insert(QStringLiteral("audioRoute"), audioRouteStr);
    out.insert(QStringLiteral("soundAction"), QStringLiteral("audioStream"));
    out.insert(QStringLiteral("pillSoundAction"), soundActionStr);
    const bool hdrActiveNow =
        (activeStream_->videoHdr10) ||
        (activeStream_->counters != nullptr &&
         activeStream_->counters->hdr10Active.load(std::memory_order_relaxed));
    const DisplayColorProbeInfo displayProbe = probeDisplayColorForScreen(activePlayScreen_.data());
    out.insert(QStringLiteral("pictureFigures"), playSurfaceStats());
    out.insert(QStringLiteral("codec"), activeStream_->videoCodec);
    out.insert(QStringLiteral("captureStrategy"), activeStream_->captureStrategy);
    out.insert(QStringLiteral("telemetryLine1"), hud.value(QStringLiteral("telemetryLine1")));
    out.insert(QStringLiteral("telemetryLine2"), hud.value(QStringLiteral("telemetryLine2")));
    out.insert(QStringLiteral("telemetryLine3"), hud.value(QStringLiteral("telemetryLine3")));
    out.insert(QStringLiteral("telemetryLine4"), hud.value(QStringLiteral("telemetryLine4")));
    out.insert(QStringLiteral("showCloseApp"), !appId.isEmpty() && !isDesktop);
    out.insert(QStringLiteral("hdrActive"), hdrActiveNow);
    out.insert(QStringLiteral("hdrMaxLuminanceNits"),
               displayProbe.maxLuminanceNits > 0 ? displayProbe.maxLuminanceNits : 1000);
    out.insert(QStringLiteral("reconfigureStatus"), reconfigureStatus_);
    out.insert(QStringLiteral("reconfigureNotice"), reconfigureNotice_);
    out.insert(QStringLiteral("reconnecting"), false);
    out.insert(QStringLiteral("isMoonlight"), false);
    out.insert(QStringLiteral("inputMode"), playInputMode_);
    out.insert(QStringLiteral("cursorSeparate"),
               rec != nullptr && rec->hasScreenState && rec->lastState.cursorSeparate);
    out.insert(QStringLiteral("supportsMultiStream"), supportsMultiStream(connId));
    out.insert(QStringLiteral("activeMultiStreamId"),
               rec != nullptr ? rec->activeMultiStreamId : QString());
    out.insert(QStringLiteral("viewerCount"),
               rec != nullptr ? static_cast<int>(rec->roster.size()) : 0);
    out.insert(QStringLiteral("isAdmin"), rec != nullptr && rec->isAdmin);
    out.insert(QStringLiteral("panicMuteGuests"), rec != nullptr && rec->panicMuteGuests);
    out.insert(QStringLiteral("switchApps"), allAppsFor(connId));

    // D-102 actionable single-fix streaming diagnostics.
    QString diagKind;
    if (activeStream_->clock != nullptr) {
        const std::uint64_t nowUs = activeStream_->clock->nowUs();
        const std::uint64_t heardUs =
            activeStream_->counters != nullptr
                ? activeStream_->counters->heardUs.load(std::memory_order_relaxed)
                : dish::screen::kUnknownUs;
        if (heardUs == dish::screen::kUnknownUs && nowUs > activeStream_->startedUs &&
            (nowUs - activeStream_->startedUs) >= 3'000'000ULL) {
            diagKind = QStringLiteral("mediaBlocked");
        }
    }
    if (diagKind.isEmpty() && activeStream_->hasLossSample &&
        activeStream_->rollingLossPercent >= 5.0) {
        diagKind = QStringLiteral("congestion");
    }
    if (diagKind.isEmpty() && activeStream_->decoder != nullptr &&
        activeStream_->decoder->activeBackend() == DecoderBackend::Software &&
        activeStream_->videoCodec != QLatin1String("h264")) {
        diagKind = QStringLiteral("swDecode");
    }
    out.insert(QStringLiteral("diagnosticKind"), diagKind);
    out.insert(QStringLiteral("diagnosticToken"), diagKind);
    return out;
}

QString ScreenSessionManager::castTvNameFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd() || !it->hasScreenState) { return {}; }
    if (it->lastState.video.on == QLatin1String("cast")) { return it->lastState.video.name; }
    return {};
}

bool ScreenSessionManager::castSentBySelfFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd() || !it->hasScreenState) { return false; }
    return it->lastState.video.on == QLatin1String("cast") &&
           it->lastState.video.sentBy == QLatin1String("self");
}

void ScreenSessionManager::syncRemoteCursorMailbox() {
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

void ScreenSessionManager::onFrameEventReadable() {
    drainWakeFd(frameNotifyFd_);
    syncRemoteCursorMailbox();
    const bool hasFrames = frameExchange_.frameCount() > 0ULL;
    const bool firstFrame = !hadFirstFrame_ && hasFrames;
    if (firstFrame) { hadFirstFrame_ = true; }
    if (hasFrames) { lastFrameMs_ = steadyNowMs(); }
    updatePictureWakeHold();
    if (frameWakeCallback_) { frameWakeCallback_(); }
    if (firstFrame) { Q_EMIT stateChanged(); }
}

void ScreenSessionManager::onStatsTick() {
    if (activeStream_ != nullptr) {
        publishTelemetrySnapshot();
        syncRemoteCursorMailbox();
    }
    if (!playSurfaceOpen()) { return; }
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

void ScreenSessionManager::onHousekeepingTick() {
    const std::int64_t now = steadyNowMs();
    bool changed = false;
    for (auto it = records_.begin(); it != records_.end(); ++it) {
        auto& record = it.value();
        if (record.closingAppId.has_value() &&
            (now - record.closingStartedMs) >= kClosingTimeoutMs) {
            const QString timedOutId = *record.closingAppId;
            record.closingAppId.reset();
            if (isSatellitePlayOpen() && activeStream_->connectionId == it.key()) {
                QString appName;
                for (const auto& app : record.lastState.apps) {
                    if (app.id == timedOutId) {
                        appName = localizedAppName(app);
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
        if (record.wakingUntilMs > 0 && now >= record.wakingUntilMs) {
            record.wakingUntilMs = 0;
            record.wakePlayAppId.reset();
            changed = true;
        }
    }
    if (sleepResumeActive_ && sleepResumeUntilMs_ > 0 && now >= sleepResumeUntilMs_) {
        sleepResumeActive_ = false;
        sleepResumeConnId_.clear();
        sleepResumeAppId_.clear();
        changed = true;
    }
    if (!reconfigureStatus_.isEmpty() && reconfigureStartedMs_ > 0 &&
        (now - reconfigureStartedMs_) >= kReconfigureSafetyTimeoutMs) {
        reconfigureStatus_.clear();
        reconfigureStartedMs_ = 0;
        changed = true;
    }
    if (!reconfigureNotice_.isEmpty() && reconfigureNoticeUntilMs_ > 0 &&
        now >= reconfigureNoticeUntilMs_) {
        reconfigureNotice_.clear();
        reconfigureNoticeUntilMs_ = 0;
        changed = true;
    }

    if (activeStream_ != nullptr && activeStream_->counters != nullptr) {
        if (activeStream_->counters->ended.load(std::memory_order_acquire) &&
            !endFetchDispatched_) {
            endFetchDispatched_ = true;
            fetchScreenState(activeStream_->connectionId);
        }
        if (activeStream_->clock != nullptr) {
            const std::uint64_t heardUs =
                activeStream_->counters->heardUs.load(std::memory_order_relaxed);
            const std::uint64_t nowUs = activeStream_->clock->nowUs();
            const std::uint64_t silentSinceUs =
                (heardUs == dish::screen::kUnknownUs) ? activeStream_->startedUs : heardUs;
            const std::uint64_t silentUs = nowUs > silentSinceUs ? (nowUs - silentSinceUs) : 0ULL;

            // Protocol 6 contract: read GET /api/screen after 5 s with no
            // accepted datagram (covers both video and sound-only streams, and
            // cases where 0 packets ever arrived).
            if (silentUs >= kStallFetchThresholdUs &&
                (activeStream_->lastStallFetchUs == 0ULL ||
                 (nowUs > activeStream_->lastStallFetchUs &&
                  (nowUs - activeStream_->lastStallFetchUs) >= kStallFetchThresholdUs))) {
                activeStream_->lastStallFetchUs = nowUs;
                fetchScreenState(activeStream_->connectionId);
            }

            if (activeStream_->hasVideo) {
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
    if (changed) { Q_EMIT stateChanged(); }
}

void ScreenSessionManager::onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch) {
    PcRecord& rec = records_[connectionId];
    if (rec.lastRequestedEpoch == std::optional<std::uint32_t>(epoch) && rec.hasScreenState) {
        return;
    }
    rec.lastRequestedEpoch = epoch;
    fetchScreenState(connectionId);
}

void ScreenSessionManager::onPoolChanged() {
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
            if (rec.wakingUntilMs > 0 && conn->state() == net::SessionState::Live) {
                rec.wakingUntilMs = 0;
                const auto wakeApp = rec.wakePlayAppId;
                rec.wakePlayAppId.reset();
                if (wakeApp.has_value() && !wakeApp->isEmpty()) { playApp(id, *wakeApp); }
                changed = true;
            }
            if (sleepResumeActive_ && !sleepResumeWasMoonlight_ && sleepResumeConnId_ == id &&
                conn->state() == net::SessionState::Live) {
                const QString resumeApp =
                    sleepResumeAppId_.isEmpty() ? QStringLiteral("desktop") : sleepResumeAppId_;
                sleepResumeActive_ = false;
                sleepResumeConnId_.clear();
                sleepResumeAppId_.clear();
                playApp(id, resumeApp);
                changed = true;
            }
        } else if (conn != nullptr && conn->screenGrant().asked && !conn->screenGrant().granted) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            if (pausedSoundConnectionId_ == id) { pausedSoundConnectionId_.clear(); }
            if (activeStream_ != nullptr && activeStream_->connectionId == id) {
                stopActiveStream(true);
                changed = true;
            }
        } else if (conn == nullptr || conn->state() == net::SessionState::Stale) {
            rec.hasScreenState = false;
            rec.lastRequestedEpoch.reset();
            if (rec.pendingPlayAppId.has_value()) {
                rec.pendingPlayAppId.reset();
                changed = true;
            }
            if (pausedSoundConnectionId_ == id) { pausedSoundConnectionId_.clear(); }
            if (activeStream_ != nullptr && activeStream_->connectionId == id) {
                const bool hadVideo = activeStream_->hasVideo;
                stopActiveStream(true);
                if (hadVideo) {
                    rec.localPictureEnd = dish::screen::PlayEndKind::ConnectionLost;
                    rec.localEndingSinceMs = steadyNowMs();
                } else {
                    notifySoundEnding(dish::screen::SoundEndNotice::ConnectionLost);
                }
                changed = true;
            }
        }
    }

    // Clean up any forgotten PC that disappeared from knownIds.
    if (activeStream_ != nullptr && !knownIds.contains(activeStream_->connectionId)) {
        stopActiveStream(true);
        changed = true;
    }
    if (!pausedSoundConnectionId_.isEmpty() && !knownIds.contains(pausedSoundConnectionId_)) {
        pausedSoundConnectionId_.clear();
        changed = true;
    }
    for (auto it = records_.begin(); it != records_.end();) {
        if (!knownIds.contains(it.key())) {
            const QString removedId = it.key();
            const bool keptByMoonlight = moonlight_ != nullptr && moonlight_->knows(removedId);
            if (!keptByMoonlight) {
                if (artCache_ != nullptr) { artCache_->purgeConnection(removedId); }
                purgeOfflineLibraryCache(removedId);
                if (quickSettingsStore_ != nullptr) { quickSettingsStore_->removePc(removedId); }
            }
            it = records_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    updateMprisState();
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    if (changed) { Q_EMIT stateChanged(); }
}

void ScreenSessionManager::onConnectionMigrated(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    if (records_.contains(oldId)) { records_.insert(newId, records_.take(oldId)); }
    if (activeStream_ != nullptr && activeStream_->connectionId == oldId) {
        activeStream_->connectionId = newId;
    }
    if (pausedSoundConnectionId_ == oldId) { pausedSoundConnectionId_ = newId; }
    if (quickSettingsStore_ != nullptr) { quickSettingsStore_->migratePcId(oldId, newId); }
    updateSoundAloneTrayState();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::fetchScreenState(const QString& connectionId) {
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

void ScreenSessionManager::applyScreenResponse(const QString& connectionId,
                                               const models::ScreenResponse& resp,
                                               bool fromSoundOnlyAct) {
    PcRecord& rec = records_[connectionId];
    if (resp.httpStatus == 403) {
        rec.grantWithdrawn = true;
        rec.lastRequestedEpoch.reset();
        if (pausedSoundConnectionId_ == connectionId) { pausedSoundConnectionId_.clear(); }
        if (activeStream_ != nullptr && activeStream_->connectionId == connectionId) {
            stopActiveStream(true);
        }
        updateMprisState();
        updateSoundAloneTrayState();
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
    // Ignore stale out-of-order GET responses carrying an older epoch.
    if (rec.hasScreenState && dish::screen::isNewer32(rec.lastState.epoch, state.epoch)) { return; }

    // Auto-sync Game Mode vs. Desktop Mode with host sessionMode unless the
    // user manually toggled the override for this session (D-99).
    if (!playInputModeUserOverride_) {
        if (state.sessionMode == QLatin1String("desktop")) {
            playInputMode_ = QStringLiteral("desktop");
        } else if (state.sessionMode == QLatin1String("game")) {
            playInputMode_ = QStringLiteral("game");
        } else if (state.app.has_value()) {
            playInputMode_ = (state.app->id == QLatin1String("desktop")) ? QStringLiteral("desktop")
                                                                         : QStringLiteral("game");
        }
    }

    const QString prevAudioRoute = rec.hasScreenState ? rec.lastState.audio.route : QString();
    rec.lastState = state;
    rec.hasScreenState = true;
    rec.grantWithdrawn = false;
    rec.grantedThisRun = true;
    rec.lastRequestedEpoch = state.epoch;
    if (!state.apps.isEmpty()) { rec.rememberedApps = state.apps; }
    if (state.multiStream.has_value()) {
        const auto& ms = *state.multiStream;
        rec.multiStreams = ms.streams;
        if (!ms.displays.isEmpty()) { rec.displays = ms.displays; }
        rec.roster = ms.roster;
        rec.isAdmin = ms.isAdmin;
        rec.panicMuteGuests = ms.panicMuteGuests;
        rec.maxVirtualDisplays = ms.maxVirtualDisplays;
        rec.activeVirtualDisplays = ms.activeVirtualDisplays;
    }
    if (wifi_ != nullptr) { wifi_->updateClientScreenEpoch(connectionId, state.epoch); }

    const bool pcStoppedEverything =
        !state.app.has_value() ||
        (state.video.on == QLatin1String("none") && state.audio.on == QLatin1String("none"));
    if (state.audio.on == QLatin1String("self") && state.audio.route != QLatin1String("none")) {
        rec.mutedLocally = false;
    }
    if (pausedSoundConnectionId_ == connectionId &&
        (pcStoppedEverything || state.video.on == QLatin1String("self") ||
         state.audio.on == QLatin1String("other") || state.audio.on == QLatin1String("self"))) {
        pausedSoundConnectionId_.clear();
    }

    if (rec.closingAppId.has_value()) {
        bool stillRunning = false;
        for (const auto& app : state.apps) {
            if (app.id == *rec.closingAppId && app.running) {
                stillRunning = true;
                if (app.closeState == QLatin1String("stillRunning")) {
                    rec.closingAppId.reset();
                    rec.stillRunningAppId = app.id;
                    rec.stillRunningAppName = localizedAppName(app);
                }
                break;
            }
        }
        if (!stillRunning) { rec.closingAppId.reset(); }
    }
    for (const auto& app : state.apps) {
        if (app.running && app.closeState == QLatin1String("stillRunning") && !isDesktopApp(app)) {
            rec.stillRunningAppId = app.id;
            rec.stillRunningAppName = localizedAppName(app);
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

    if (state.ended.has_value() && state.ended->what == QLatin1String("sound") &&
        state.ended->epoch != rec.lastSoundEndingEpoch) {
        rec.lastSoundEndingEpoch = state.ended->epoch;
        if (pausedSoundConnectionId_ == connectionId) { pausedSoundConnectionId_.clear(); }
        notifySoundEnding(dish::screen::soundEndNoticeFor(state.ended->reason.toStdString()));
    }

    const bool openHereNow =
        (activeStream_ != nullptr && activeStream_->connectionId == connectionId &&
         activeStream_->hasVideo) ||
        state.video.on == QLatin1String("self");
    if (openHereNow && state.audio.route == QLatin1String("none") &&
        prevAudioRoute != QLatin1String("none")) {
        rec.soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
    }

    if (fromSoundOnlyAct && state.app.has_value() && state.audio.on != QLatin1String("self")) {
        if (openHereNow) {
            rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else {
            notifySoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }

    reconcileStream(connectionId, state);
    if (activeStream_ != nullptr && activeStream_->connectionId == connectionId) {
        updateActiveStreamMetadata(connectionId, state);
        publishTelemetrySnapshot();
    }
    updateMprisState();
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::applyWriteFailure(const QString& connectionId, int httpStatus,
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
        if (notifications_ != nullptr) {
            models::DishNotification n;
            n.kind = QStringLiteral("screen.castUnavailable");
            n.severity = models::DishNotification::Severity::Warn;
            n.message = !deadName.isEmpty() ? tr("%1 is no longer available.").arg(deadName)
                                            : tr("That TV is no longer available.");
            notifications_->post(std::move(n));
        }
        refreshTargets(connectionId);
    } else if (httpStatus == 422 && errCode == QLatin1String(proto::kErrNothingPlayable)) {
        if (soundOnlyAct) {
            if (isSatellitePlayOpen() && activeStream_->connectionId == connectionId) {
                rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
            } else {
                notifySoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
            }
        } else if (videoAct) {
            rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
            rec.localEndingSinceMs = steadyNowMs();
        }
    } else if (soundOnlyAct) {
        if (isSatellitePlayOpen() && activeStream_->connectionId == connectionId) {
            rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else {
            notifySoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
        }
    }
    Q_EMIT stateChanged();
}

void ScreenSessionManager::reconcileStream(const QString& connectionId,
                                           const models::ScreenStateDto& state) {
    const auto snap = buildSnapshot(connectionId);
    const bool activeForThisPc =
        activeStream_ != nullptr && activeStream_->connectionId == connectionId;
    const std::uint32_t currentId = activeForThisPc ? activeStream_->streamId : 0U;

    const dish::screen::ViewerStep step = dish::screen::viewerStepFor(snap, currentId);
    switch (step) {
    case dish::screen::ViewerStep::Idle:
        break;
    case dish::screen::ViewerStep::ReleaseForeignViewer: {
        // Per contract: only release a foreign viewer when no write of our own
        // is in flight, so we never kill a stream we just requested.
        const auto recIt = records_.constFind(connectionId);
        if (recIt != records_.constEnd() && recIt->writesInFlight > 0U) { break; }
        const auto clearWrite =
            dish::screen::screenWriteFor(dish::screen::PlayAct::ReleaseForeignViewer, snap);
        if (!clearWrite.isEmpty()) { sendSparseWrite(connectionId, clearWrite, false); }
        break;
    }
    case dish::screen::ViewerStep::Stop:
        if (activeForThisPc) { stopActiveStream(true); }
        break;
    case dish::screen::ViewerStep::StartOrKeep:
        if (activeForThisPc && state.stream.has_value() && currentId == state.stream->id) {
            reconcileActiveStreamMedia(connectionId, state);
        } else if (state.stream.has_value()) {
            startStream(connectionId, *state.stream);
        }
        break;
    case dish::screen::ViewerStep::ReopenNewStream:
        if (state.stream.has_value()) { startStream(connectionId, *state.stream); }
        break;
    }
}

void ScreenSessionManager::reconcileActiveStreamMedia(const QString& connectionId,
                                                      const models::ScreenStateDto& state) {
    if (activeStream_ == nullptr || !state.stream.has_value()) { return; }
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
            if (startVideoDecoderOn(*activeStream_, connectionId, video)) {
                activeStream_->hasVideo = true;
                hadFirstFrame_ = false;
                lastFrameMs_ = steadyNowMs();
                if (activeStream_->receiver != nullptr) { activeStream_->receiver->wake(); }
            }
        } else if (activeStream_->decoder != nullptr) {
            activeStream_->decoder->setStreamHdr10(wantHdr10);
        }
        // Law S-1: always update counters->hdr10Active even on
        // paramsChanged == true (e.g. Fast Path 2 HDR10 -> SDR) so
        // playWindowState() and telemetry immediately reflect SDR revert.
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
        if (activeStream_->audio == nullptr || activeStream_->audioChannels != desiredChannels) {
            if (activeStream_->audio != nullptr) { stopAudioOutputOn(*activeStream_); }
            startAudioOutputOn(*activeStream_, connectionId, activeStream_->hasVideo);
        }
    }
    updateHousekeepingCadence();
}

bool ScreenSessionManager::startVideoDecoderOn(ActiveStream& active, const QString& connectionId,
                                               const models::StreamVideoDto& video) {
    const auto codecId = videoCodecFromWireName(video.codec.toStdString());
    const ProbedVideoCodec* probed = codecId.has_value() ? videoCaps_.find(*codecId) : nullptr;
    if (!codecId.has_value() || probed == nullptr || probed->backends.empty()) {
        records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
        records_[connectionId].localEndingSinceMs = steadyNowMs();
        const auto snap = buildSnapshot(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        false);
        return false;
    }

    ScreenVideoDecoder::Callbacks decCbs;
    decCbs.context = active.decoderCbCtx.get();
    decCbs.requestRecoveryWake = [](void* ctx) {
        const auto* cbCtx = static_cast<const DecoderCallbackContext*>(ctx);
        if (cbCtx != nullptr) { signalWakeFd(cbCtx->receiverWakeFd); }
    };
    decCbs.onFatalDecoderFailure = [](void* ctx) {
        const auto* cbCtx = static_cast<const DecoderCallbackContext*>(ctx);
        if (cbCtx == nullptr || cbCtx->manager == nullptr) { return; }
        ScreenSessionManager* mgr = cbCtx->manager;
        QMetaObject::invokeMethod(
            mgr, [mgr] { mgr->handleFatalVideoDecoderFailure(); }, Qt::QueuedConnection);
    };
    active.decoder = std::make_unique<ScreenVideoDecoder>(
        *codecId, probed->backends, video.fps > 0 ? static_cast<std::uint32_t>(video.fps) : 60U,
        *active.decoderLink, *active.clock, frameExchange_, decCbs, active.decoderWakeFd,
        video.isHdr10(), active.maxFrameBytes, priority_);
    if (!active.decoder->start()) {
        active.decoder.reset();
        records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
        records_[connectionId].localEndingSinceMs = steadyNowMs();
        const auto snap = buildSnapshot(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        false);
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

void ScreenSessionManager::stopVideoDecoderOn(ActiveStream& active) {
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

bool ScreenSessionManager::startAudioOutputOn(ActiveStream& active, const QString& connectionId,
                                              bool hasVideo) {
    if (active.soundLink != nullptr) {
        dish::screen::SoundPacket stale;
        while (active.soundLink->packets.pop(&stale, 1U) == 1U) {}
    }
    std::size_t audioChannels = dish::screen::kSoundChannels;
    if (const auto recIt = records_.constFind(connectionId);
        recIt != records_.constEnd() && recIt->hasScreenState) {
        if (const auto& stream = recIt->lastState.stream; stream.has_value()) {
            if (const auto& audio = stream->audio; audio.has_value()) {
                const int ch = audio->channels;
                if (ch == 2 || ch == 6 || ch == 8) { audioChannels = static_cast<std::size_t>(ch); }
            }
        }
    }
    active.audio = std::make_unique<ScreenAudioOutput>(
        *active.soundLink,
        [this] {
            QMetaObject::invokeMethod(
                this, [this] { handleAudioDeviceLost(); }, Qt::QueuedConnection);
        },
        priority_, active.audioWakeFd, audioChannels,
        ScreenAudioOutput::EndpointLossPolicy::RecoverOrStop);
    active.audio->setLocalMuted(userLocalSoundMuted_);
    if (!active.audio->start(headlessAudioForTest_)) {
        active.audio.reset();
        active.hasAudio = false;
        if (!hasVideo) {
            notifySoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
            const auto snap = buildSnapshot(connectionId);
            sendSparseWrite(
                connectionId,
                dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
                /*soundOnlyAct=*/false);
            return false;
        }
        records_[connectionId].soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        return false;
    }
    active.audioChannels = static_cast<int>(audioChannels);
    active.hasAudio = true;
    return true;
}

void ScreenSessionManager::stopAudioOutputOn(ActiveStream& active) {
    if (active.audio != nullptr) {
        active.audio->stop();
        active.audio.reset();
    }
    active.audioChannels = 0;
    active.hasAudio = false;
}

void ScreenSessionManager::startStream(const QString& connectionId,
                                       const models::ScreenStreamDto& stream) {
    releaseOtherActiveStream(connectionId);
    stopActiveStream(true);

    if (wifi_ == nullptr) { return; }
    auto* conn = wifi_->get(connectionId);
    if (conn == nullptr) { return; }

    const auto pairingBytes = wifi_->sessionPairingKey(connectionId);
    const auto saltBytes = dish::util::fromHex(stream.salt.toStdString());
    const auto tagBytes = dish::util::fromHex(stream.viewerTag.toStdString());
    const std::string aeadStd = stream.aead.toStdString();
    const auto cipher = dish::screen::mediaCipherFromName(aeadStd.c_str());
    const auto peer =
        makeIpv4Peer(conn->server().ip.toStdString(), static_cast<std::uint16_t>(stream.port));
    if (!pairingBytes.has_value() || !saltBytes.has_value() ||
        saltBytes->size() != dish::screen::kStreamSaltBytes || !tagBytes.has_value() ||
        tagBytes->size() != dish::screen::kViewerTagBytes || !cipher.has_value() ||
        !peer.has_value()) {
        applyWriteFailure(connectionId, 422, QString::fromLatin1(proto::kErrNothingPlayable),
                          !stream.video.has_value(), stream.video.has_value());
        return;
    }

    dish::screen::StreamSalt streamSalt{};
    std::copy(saltBytes->begin(), saltBytes->end(), streamSalt.begin());
    dish::screen::ViewerTag expectedTag{};
    std::copy(tagBytes->begin(), tagBytes->end(), expectedTag.begin());
    dish::screen::StreamKeys keys;
    if (!identity_.deriveOnce(*pairingBytes, streamSalt, expectedTag, stream.id, keys)) {
        applyWriteFailure(connectionId, 422, QString::fromLatin1(proto::kErrNothingPlayable),
                          !stream.video.has_value(), stream.video.has_value());
        return;
    }

    auto active = std::make_unique<ActiveStream>();
    active->connectionId = connectionId;
    active->streamId = stream.id;
    active->captureStrategy = stream.captureStrategy;
    active->hasVideo = stream.video.has_value();
    active->hasAudio = stream.audio.has_value();
    if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
    if (mediaSockFd_ < 0) { return; }

    active->decoderWakeFd = openWakeFd();
    active->audioWakeFd = openWakeFd();
    if (active->decoderWakeFd < 0 || active->audioWakeFd < 0) { return; }

    active->clock = std::make_unique<dish::screen::StreamClock>();
    active->decoderLink = std::make_unique<dish::screen::DecoderLink>();
    active->soundLink = std::make_unique<dish::screen::SoundLink>();
    active->counters = std::make_unique<dish::screen::ViewerCounters>();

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
    active->maxFrameBytes = offer.maxFrameBytes;

    // Construct receiver BEFORE starting decoder/audio so receiver->wakeFd()
    // is open and immutable for the entire lifetime of ActiveStream; receiver
    // thread starts only after decoder/audio are armed.
    ScreenMediaReceiver::Wakes wakes;
    wakes.context = active.get();
    wakes.frameReady = [](void* ctx) {
        const auto* st = static_cast<const ActiveStream*>(ctx);
        if (st != nullptr) { signalWakeFd(st->decoderWakeFd); }
    };
    wakes.soundReady = [](void* ctx) {
        const auto* st = static_cast<const ActiveStream*>(ctx);
        if (st != nullptr) { signalWakeFd(st->audioWakeFd); }
    };
    active->receiver = std::make_unique<ScreenMediaReceiver>(
        mediaSockFd_, *peer, offer, keys, *active->clock, *active->decoderLink, *active->soundLink,
        *active->counters, wakes, priority_);
    active->decoderCbCtx = std::make_unique<DecoderCallbackContext>(
        DecoderCallbackContext{active->receiver->wakeFd(), this});

    if (stream.video.has_value()) {
        if (!startVideoDecoderOn(*active, connectionId, *stream.video)) { return; }
    }

    if (stream.audio.has_value()) {
        if (!startAudioOutputOn(*active, connectionId, stream.video.has_value()) &&
            !stream.video.has_value()) {
            return;
        }
    } else if (stream.video.has_value()) {
        const auto snap = buildSnapshot(connectionId);
        if (snap.audioRoute == dish::screen::AudioRoute::Off) {
            records_[connectionId].soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        } else if (snap.audioRoute == dish::screen::AudioRoute::Picture &&
                   (!snap.hostSoundKnown || snap.hostSoundSupported)) {
            records_[connectionId].soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
        }
    }

    if (!active->receiver->start()) { return; }
    active->startedUs = active->clock->nowUs();

    activeStream_ = std::move(active);
    pausedSoundConnectionId_.clear();
    hadFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    userLocalSoundMuted_ = false;
    endFetchDispatched_ = false;
    if (activeStream_->hasVideo) { lastFrameMs_ = steadyNowMs(); }
    if (const auto recIt = records_.constFind(connectionId);
        recIt != records_.constEnd() && recIt->hasScreenState) {
        updateActiveStreamMetadata(connectionId, recIt->lastState);
    }
    publishTelemetrySnapshot();
    updateMprisState();
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    updateHousekeepingCadence();
}

void ScreenSessionManager::stopActiveStream(bool clearExchange) {
    activeStream_.reset();
    activeStreamAppId_.clear();
    liveSessionOverride_.reset();
    reconfigureStatus_.clear();
    reconfigureStartedMs_ = 0;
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
    updateHousekeepingCadence();
}

void ScreenSessionManager::releaseOtherActiveStream(const QString& incomingConnId) {
    if (isMoonlightPlayOpen() && activeMoonlightHostUuid_ != incomingConnId) {
        activeMoonlightHostUuid_.clear();
        activeMoonlightAppId_.clear();
        activeMoonlightAppName_.clear();
        heldMoonlightKeys_.clear();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        frameExchange_.clear();
    }
    if (activeStream_ == nullptr || activeStream_->connectionId == incomingConnId ||
        activeStream_->releaseSent) {
        return;
    }
    const QString prevConn = activeStream_->connectionId;
    const auto snap = buildSnapshot(prevConn);
    if (activeStream_->hasVideo || activeStream_->hasAudio) {
        activeStream_->releaseSent = true;
        sendSparseWrite(
            prevConn,
            dish::screen::screenWriteFor(dish::screen::PlayAct::OtherPcTookSoundOrPicture, snap),
            /*soundOnlyAct=*/false);
    }
}

void ScreenSessionManager::handleAudioDeviceLost() {
    if (activeStream_ == nullptr || !activeStream_->hasAudio) { return; }
    const QString connId = activeStream_->connectionId;
    const bool soundAlone = !activeStream_->hasVideo;
    if (soundAlone) {
        pausedSoundConnectionId_ = connId;
    } else {
        records_[connId].soundOffUntilMs = steadyNowMs() + kTransientPillNoticeMs;
    }
    const auto snap = buildSnapshot(connId);
    sendSparseWrite(connId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
                    /*soundOnlyAct=*/false);
    if (soundAlone) { mpris_.setState(MprisSoundState::Paused); }
    Q_EMIT stateChanged();
}

void ScreenSessionManager::handleFatalVideoDecoderFailure() {
    if (activeStream_ == nullptr || !activeStream_->hasVideo) { return; }
    const QString connId = activeStream_->connectionId;
    const auto snap = buildSnapshot(connId);
    const bool keepSoundAlone = activeStream_->hasAudio &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    records_[connId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
    records_[connId].localEndingSinceMs = steadyNowMs();
    if (keepSoundAlone) {
        stopVideoDecoderOn(*activeStream_);
        sendSparseWrite(connId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        /*soundOnlyAct=*/false);
    } else {
        stopActiveStream(true);
        sendSparseWrite(connId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap),
                        /*soundOnlyAct=*/false);
    }
    updateMprisState();
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::updateMprisState() {
    if (activeStream_ != nullptr && activeStream_->hasVideo) {
        pausedSoundConnectionId_.clear();
        mpris_.setState(MprisSoundState::Unregistered);
        return;
    }
    if (activeStream_ != nullptr && !activeStream_->hasVideo && activeStream_->hasAudio) {
        mpris_.setState(MprisSoundState::Playing);
        return;
    }
    if (!pausedSoundConnectionId_.isEmpty()) {
        mpris_.setState(MprisSoundState::Paused);
        return;
    }
    mpris_.setState(MprisSoundState::Unregistered);
}

void ScreenSessionManager::updateSoundAloneTrayState() {
    if (activeStream_ != nullptr && !activeStream_->hasVideo && activeStream_->hasAudio) {
        soundAlonePcName_.set(pcDisplayName(activeStream_->connectionId).toStdString());
        return;
    }
    soundAlonePcName_.set(std::string{});
}

void ScreenSessionManager::updatePictureWakeHold() {
    const bool awake = reducer::screenPictureAwakeAt(playSurfaceOpen(), playSurfaceVisible_,
                                                     lastFrameMs_, steadyNowMs());
    if (awake == lastPictureAwake_) { return; }
    lastPictureAwake_ = awake;
    screenPictureAwake_.set(awake);
}

void ScreenSessionManager::updateHousekeepingCadence() {
    const int desired =
        activeStream_ != nullptr ? kHousekeepingActiveIntervalMs : kHousekeepingIdleIntervalMs;
    if (housekeepingTimer_.interval() != desired) { housekeepingTimer_.setInterval(desired); }
}

void ScreenSessionManager::updateActiveStreamMetadata(const QString& connectionId,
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

void ScreenSessionManager::publishTelemetrySnapshot() noexcept {
    if (activeStream_ == nullptr || activeStream_->counters == nullptr) {
        telemetryMailbox_.reset();
        return;
    }
    constexpr auto kRelaxed = std::memory_order_relaxed;
    const auto& c = *activeStream_->counters;
    const PictureStats pStats = frameExchange_.stats();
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

models::ViewerOfferDto ScreenSessionManager::buildViewerOffer(const QString& connectionId,
                                                              int mediaPort) const {
    const dish::screen::DisplayProbeSnapshot display = currentDisplayProbe();
    const int offeredMaxFps = std::max(240, display.refreshHz);

    models::ViewerOfferDto offer;
    offer.port = mediaPort;
    offer.salt = QString::fromStdString(identity_.saltHex());
    offer.aead.push_back(QStringLiteral("chacha20poly1305"));
    if (dish::screen::hasHardwareAes()) { offer.aead.push_front(QStringLiteral("aes256gcm")); }
    for (const ProbedVideoCodec& probed : videoCaps_.codecs) {
        if (probed.backends.empty()) { continue; }
        models::ViewerVideoOfferDto vOffer;
        vOffer.codec = QString::fromStdString(probed.wireName);
        vOffer.maxWidth = std::max(3840, display.width);
        vOffer.maxHeight = std::max(2160, display.height);
        vOffer.maxFps = offeredMaxFps;
        vOffer.hdr10 = probed.hdr10;
        vOffer.chroma = QStringList{QStringLiteral("420")};
        if (probed.chroma444) { vOffer.chroma.push_back(QStringLiteral("444")); }
        offer.video.push_back(std::move(vOffer));
    }
    offer.audio.codecs = QStringList{QStringLiteral("opus")};
    offer.audio.maxChannels = display.maxAudioChannels;
    offer.cursor = true;
    // Codec/chroma switches allocate a fresh streamId (omitting `keep`) to
    // prevent cross-codec UDP packet races on the same streamId.
    offer.liveCodecSwitch = false;

    offer.display.width = display.width;
    offer.display.height = display.height;
    offer.display.refreshHz = display.refreshHz;
    offer.display.hdr10 = display.hdr10;
    offer.display.maxLuminanceNits = display.maxLuminanceNits;

    offer.link = QStringLiteral("wifi");
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(connectionId)) {
            offer.link = detectLinkTypeForPeer(conn->server().ip);
        }
    }
    return offer;
}

QJsonObject ScreenSessionManager::serializeQuickSettingsJson(
    const dish::screen::ResolvedStreamSettings& resolved, bool clientChroma444Supported) {
    const auto& qs = resolved.effective;
    QJsonObject qsObj;
    const int wireW = qs.resolution == dish::screen::ResolutionPreset::Native
                          ? resolved.resolvedWidth
                          : qs.maxWidth;
    const int wireH = qs.resolution == dish::screen::ResolutionPreset::Native
                          ? resolved.resolvedHeight
                          : qs.maxHeight;
    qsObj.insert(QStringLiteral("maxWidth"), wireW);
    qsObj.insert(QStringLiteral("maxHeight"), wireH);
    qsObj.insert(QStringLiteral("maxFps"), qs.maxFps);
    qsObj.insert(QStringLiteral("maxBitrateKbps"), qs.maxBitrateKbps);
    qsObj.insert(QStringLiteral("hdr"),
                 QString::fromLatin1(dish::screen::hdrPreferenceWireToken(qs.hdr).data()));
    const auto wireCodec = qs.codec == dish::screen::CodecPreference::PyroWave
                               ? dish::screen::CodecPreference::Auto
                               : qs.codec;
    qsObj.insert(QStringLiteral("codec"),
                 QString::fromLatin1(dish::screen::codecPreferenceWireToken(wireCodec).data()));
    const auto wireChroma =
        clientChroma444Supported ? qs.chroma : dish::screen::ChromaSubsampling::Yuv420;
    qsObj.insert(QStringLiteral("chroma"),
                 QString::fromLatin1(dish::screen::chromaWireToken(wireChroma).data()));
    qsObj.insert(QStringLiteral("audioChannels"), qs.audioChannels);
    qsObj.insert(
        QStringLiteral("soundStrategy"),
        QString::fromLatin1(dish::screen::soundStrategyWireToken(qs.soundStrategy).data()));
    qsObj.insert(QStringLiteral("pacingMode"),
                 QString::fromLatin1(dish::screen::pacingModeWireToken(qs.pacing).data()));
    qsObj.insert(
        QStringLiteral("displayStrategy"),
        QString::fromLatin1(dish::screen::displayStrategyWireToken(qs.displayStrategy).data()));
    return qsObj;
}

models::ScreenWriteRequest ScreenSessionManager::buildLiveQuickSettingsWrite(
    const dish::screen::ResolvedStreamSettings& resolved, bool clientChroma444Supported) {
    models::ScreenWriteRequest req;
    req.video = QStringLiteral("self");
    req.quickSettings = serializeQuickSettingsJson(resolved, clientChroma444Supported);
    // Contract parity: sessionMode is always a top-level POST /api/screen field
    // (never inside quickSettings) and includes "auto" so reverting to Auto resets
    // any prior host sessionMode override.
    req.sessionMode = QString::fromLatin1(
        dish::screen::sessionModeWireToken(resolved.effective.sessionMode).data());
    return req;
}

void ScreenSessionManager::sendSparseWrite(const QString& connectionId,
                                           const dish::screen::SparseScreenWrite& write,
                                           bool soundOnlyAct) {
    if (wifi_ == nullptr || connectionId.isEmpty() || write.isEmpty()) { return; }
    models::ScreenWriteRequest req;
    if (write.app.has_value()) { req.app = QString::fromStdString(*write.app); }
    if (write.video.has_value()) { req.video = QString::fromStdString(*write.video); }
    if (write.audio.has_value()) { req.audio = QString::fromStdString(*write.audio); }
    if (write.keepStream && activeStream_ != nullptr &&
        activeStream_->connectionId == connectionId) {
        // Omit `keep` when upgrading a sound-only stream (maxFrameBytes == 0)
        // to include video so Satellite issues a fresh video-capable stream.
        const bool upgradingSoundOnlyToVideo =
            write.video.has_value() && *write.video == "self" && activeStream_->maxFrameBytes == 0U;
        if (!upgradingSoundOnlyToVideo) { req.keep = activeStream_->streamId; }
    }
    if (write.needsViewer) {
        if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
        const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
        const int port = boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
        req.viewer = buildViewerOffer(connectionId, port);
        const QString targetApp = req.app.value_or(currentPlayAppId());
        const auto resolved = resolvedStreamSettingsFor(connectionId, targetApp,
                                                        /*includeLive=*/false);
        if (!resolved.effective.isDefaultAuto()) {
            req.quickSettings =
                serializeQuickSettingsJson(resolved, resolved.display.chroma444Supported);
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

void ScreenSessionManager::playApp(const QString& connectionId, const QString& appId) {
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
        isSatellitePlayOpen() && activeStream_->connectionId == connectionId;

    if (hooks_.bindUnboundPads) {
        const auto bound = hooks_.bindUnboundPads(connectionId);
        if (!bound.empty() && !openingSurfaceHere && !alreadyShowingHere) {
            notifyBindingsMade(connectionId, bound);
        }
    }

    if (openingSurfaceHere) {
        releaseOtherActiveStream(connectionId);
        liveSessionOverride_.reset();
    }
    activeStreamAppId_ = appId;
    sendSparseWrite(connectionId, write, /*soundOnlyAct=*/false);
    if (alreadyShowingHere) { Q_EMIT raisePlayWindowRequested(); }
}

void ScreenSessionManager::showScreenHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::None;
    const bool alreadyShowingHere =
        isSatellitePlayOpen() && activeStream_->connectionId == connectionId;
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

void ScreenSessionManager::showScreenOn(const QString& connectionId, const QString& target) {
    if (connectionId.isEmpty() || target.isEmpty()) { return; }
    if (target == QLatin1String("none")) {
        stopScreen(connectionId);
        return;
    }
    if (target == QLatin1String("self")) {
        showScreenHere(connectionId);
        return;
    }
    // D-91: Casting a PC to a TV binds connected unbound controllers so you can
    // pick up the pad and play immediately on the TV (with Undo toast).
    if (hooks_.bindUnboundPads) {
        const auto bound = hooks_.bindUnboundPads(connectionId);
        if (!bound.empty()) { notifyBindingsMade(connectionId, bound); }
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

void ScreenSessionManager::stopScreen(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = buildSnapshot(connectionId);
    sendSparseWrite(connectionId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap),
                    /*soundOnlyAct=*/false);
    if (activeStream_ != nullptr && activeStream_->connectionId == connectionId &&
        activeStream_->hasVideo) {
        stopActiveStream(true);
        Q_EMIT stateChanged();
    }
}

void ScreenSessionManager::toggleSoundHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = buildSnapshot(connectionId);
    const bool alreadyHere = snap.audioRoute == dish::screen::AudioRoute::Device &&
                             dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    if (alreadyHere) {
        pausedSoundConnectionId_.clear();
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

void ScreenSessionManager::setSoundRoute(const QString& connectionId, const QString& route) {
    if (connectionId.isEmpty()) { return; }
    const auto snap = buildSnapshot(connectionId);
    if (route == QLatin1String("self")) {
        records_[connectionId].mutedLocally = false;
        userLocalSoundMuted_ = false;
        if (activeStream_ != nullptr && activeStream_->connectionId == connectionId &&
            activeStream_->audio != nullptr) {
            activeStream_->audio->setLocalMuted(false);
        }
        releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        /*soundOnlyAct=*/true);
    } else if (route == QLatin1String("picture")) {
        records_[connectionId].mutedLocally = false;
        userLocalSoundMuted_ = false;
        if (activeStream_ != nullptr && activeStream_->connectionId == connectionId &&
            activeStream_->audio != nullptr) {
            activeStream_->audio->setLocalMuted(false);
        }
        pausedSoundConnectionId_.clear();
        const bool askingSoundForLocalPicture =
            isSatellitePlayOpen() && activeStream_->connectionId == connectionId;
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        /*soundOnlyAct=*/askingSoundForLocalPicture);
    } else if (route == QLatin1String("none")) {
        records_[connectionId].mutedLocally = true;
        userLocalSoundMuted_ = false;
        pausedSoundConnectionId_.clear();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundOff, snap),
                        /*soundOnlyAct=*/false);
    }
}

void ScreenSessionManager::setLocalSoundMuted(const QString& connectionId, bool muted) {
    if (connectionId.isEmpty() || userLocalSoundMuted_ == muted) { return; }
    userLocalSoundMuted_ = muted;
    if (isMoonlightPlayOpen() && activeMoonlightHostUuid_ == connectionId &&
        moonlight_ != nullptr) {
        moonlight_->setPlayAudioMuted(muted);
    } else if (activeStream_ != nullptr && activeStream_->connectionId == connectionId &&
               activeStream_->audio != nullptr) {
        activeStream_->audio->setLocalMuted(muted);
    }
    Q_EMIT stateChanged();
    Q_EMIT statsChanged();
}

void ScreenSessionManager::closeApp(const QString& connectionId, const QString& appId, bool force) {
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

void ScreenSessionManager::forceCloseApp(const QString& connectionId, const QString& appId) {
    closeApp(connectionId, appId, /*force=*/true);
}

void ScreenSessionManager::dismissStillRunningBanner(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    auto it = records_.find(connectionId);
    if (it == records_.end()) { return; }
    if (!it->stillRunningAppId.has_value() && it->stillRunningUntilMs == 0) { return; }
    it->stillRunningAppId.reset();
    it->stillRunningAppName.clear();
    it->stillRunningUntilMs = 0;
    Q_EMIT stateChanged();
}

void ScreenSessionManager::refreshTargets(const QString& connectionId) {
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

void ScreenSessionManager::leavePlaySurface() {
    if (sleepResumeActive_) {
        sleepResumeActive_ = false;
        sleepResumeConnId_.clear();
        sleepResumeAppId_.clear();
        Q_EMIT stateChanged();
        return;
    }
    if (isMoonlightPlayOpen()) {
        releaseAllPlayKeys();
        activeMoonlightHostUuid_.clear();
        activeMoonlightAppId_.clear();
        activeMoonlightAppName_.clear();
        heldMoonlightKeys_.clear();
        liveSessionOverride_.reset();
        reconfigureStatus_.clear();
        reconfigureNotice_.clear();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        frameExchange_.clear();
        Q_EMIT stateChanged();
        return;
    }
    if (activeStream_ == nullptr || !activeStream_->hasVideo) { return; }
    releaseAllPlayKeys();
    const QString connId = activeStream_->connectionId;
    const auto snap = buildSnapshot(connId);
    const bool keepSoundAlone = activeStream_->hasAudio &&
                                snap.audioRoute == dish::screen::AudioRoute::Device &&
                                dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self;
    const auto recIt = records_.find(connId);
    if (supportsMultiStream(connId) && recIt != records_.end() &&
        !recIt->activeMultiStreamId.isEmpty()) {
        if (keepSoundAlone && wifi_ != nullptr) {
            stopVideoDecoderOn(*activeStream_);
            models::MultiStreamPatchRequest patch;
            patch.displayMode = QStringLiteral("none");
            patch.audioRoute = QStringLiteral("device_only");
            wifi_->patchScreenStream(connId, recIt->activeMultiStreamId, patch, uiAcceptLanguage(),
                                     [this, connId](const models::MultiStreamResponseDto&) {
                                         refreshMultiStreamState(connId);
                                     });
            updateMprisState();
            updateSoundAloneTrayState();
            updatePictureWakeHold();
            Q_EMIT stateChanged();
            return;
        }
        leaveMultiStream(connId, /*stopApp=*/false);
        return;
    }
    if (keepSoundAlone) {
        // Leave keeps Sound-Alone alive: stop only the local video pipeline and
        // keep the existing streamId & ViewerIdentity running for audio.
        stopVideoDecoderOn(*activeStream_);
        sendSparseWrite(connId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                        /*soundOnlyAct=*/false);
        updateMprisState();
        updateSoundAloneTrayState();
        updatePictureWakeHold();
        Q_EMIT stateChanged();
        return;
    }
    stopScreen(connId);
}

void ScreenSessionManager::stopSoundAlone() {
    QString connId;
    if (activeStream_ != nullptr && !activeStream_->hasVideo && activeStream_->hasAudio) {
        connId = activeStream_->connectionId;
        stopActiveStream(true);
    }
    pausedSoundConnectionId_.clear();
    updateMprisState();
    updateSoundAloneTrayState();
    if (!connId.isEmpty()) {
        const auto snap = buildSnapshot(connId);
        sendSparseWrite(
            connId, dish::screen::screenWriteFor(dish::screen::PlayAct::SystemStoppedSound, snap),
            /*soundOnlyAct=*/false);
        Q_EMIT stateChanged();
    }
}

void ScreenSessionManager::setPlaySurfaceVisible(bool visible) {
    if (playSurfaceVisible_ == visible) { return; }
    playSurfaceVisible_ = visible;
    if (visible && playSurfaceOpen()) { lastFrameMs_ = steadyNowMs(); }
    updatePictureWakeHold();
}

void ScreenSessionManager::setMainWindowVisible(bool visible) {
    if (mainWindowVisible_ == visible) { return; }
    mainWindowVisible_ = visible;
    if (visible && pendingSoundEndNotice_ != dish::screen::SoundEndNotice::None) {
        const auto notice = pendingSoundEndNotice_;
        const std::int64_t ageMs = steadyNowMs() - pendingSoundEndAtMs_;
        pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
        pendingSoundEndAtMs_ = 0;
        if (ageMs < kLocalEndingTtlMs) { postSoundEndingToast(notice); }
    }
}

void ScreenSessionManager::cancelPendingPlay(const QString& connectionId) {
    auto it = records_.find(connectionId);
    if (it != records_.end() && it->pendingPlayAppId.has_value()) {
        it->pendingPlayAppId.reset();
        Q_EMIT stateChanged();
    }
}

dish::screen::ScreenSnapshot
ScreenSessionManager::buildSnapshot(const QString& connectionId) const {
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
                    st.stream->viewerTag == QString::fromStdString(identity_.tagHex());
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

QString ScreenSessionManager::pcDisplayName(const QString& connectionId) const {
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

QString ScreenSessionManager::formatStatusText(const dish::screen::PlayStatus& status) const {
    switch (status.kind) {
    case dish::screen::PlayStatusKind::StoppedResponding:
        return tr("Stopped responding");
    case dish::screen::PlayStatusKind::NotConnected:
        return tr("Not connected");
    case dish::screen::PlayStatusKind::Connecting:
        return tr("Connecting…");
    case dish::screen::PlayStatusKind::PcBusy:
        return tr("PC is busy");
    case dish::screen::PlayStatusKind::PcConnectionLost:
    case dish::screen::PlayStatusKind::StreamConnectionLost:
        return tr("Connection lost");
    case dish::screen::PlayStatusKind::Offline:
        return tr("Offline");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return tr("Needs pairing");
    case dish::screen::PlayStatusKind::IdentityChanged:
        return tr("Security identity changed");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::UpdateDish:
        return tr("Update needed");
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return tr("Needs Satellite %1 or later").arg(proto::kProtocolVersionScreen);
    case dish::screen::PlayStatusKind::ScreenOffOnPc:
        return tr("Screen off on the PC");
    case dish::screen::PlayStatusKind::ScreenNotSupported:
        return tr("Screen not supported");
    case dish::screen::PlayStatusKind::ScreenNotAvailable:
        return tr("Screen not available");
    case dish::screen::PlayStatusKind::Starting:
        return tr("Starting…");
    case dish::screen::PlayStatusKind::ShowingHere:
        return tr("Showing here");
    case dish::screen::PlayStatusKind::OnCastTv:
        return tr("On %1").arg(QString::fromStdString(status.castName));
    case dish::screen::PlayStatusKind::OnAnotherDevice:
        return tr("On another device");
    case dish::screen::PlayStatusKind::CouldNotStart:
        return tr("Couldn’t start");
    case dish::screen::PlayStatusKind::CouldNotShow:
        return tr("Couldn’t show the screen");
    case dish::screen::PlayStatusKind::Stopped:
        return tr("Stopped");
    case dish::screen::PlayStatusKind::AppClosed:
        return tr("App closed");
    case dish::screen::PlayStatusKind::Ready:
        return tr("Ready");
    }
    return tr("Ready");
}

QString ScreenSessionManager::formatFixLabel(dish::screen::PlayStatusKind kind, bool& tonal) const {
    tonal = false;
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
        return tr("Try again");
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return tr("Reconnect now");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return tr("Pair again");
    case dish::screen::PlayStatusKind::IdentityChanged:
        tonal = true;
        return tr("Pair again");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return tr("How to update");
    case dish::screen::PlayStatusKind::UpdateDish:
        return tr("Update Dish");
    default:
        return {};
    }
}

QString ScreenSessionManager::formatFixAction(dish::screen::PlayStatusKind kind) {
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return QStringLiteral("reconnect");
    case dish::screen::PlayStatusKind::NeedsPairing:
    case dish::screen::PlayStatusKind::IdentityChanged:
        return QStringLiteral("pair");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return QStringLiteral("updateSatellite");
    case dish::screen::PlayStatusKind::UpdateDish:
        return QStringLiteral("updateDish");
    default:
        return {};
    }
}

QVariantList ScreenSessionManager::playCards() const {
    QVariantList cards;
    if (wifi_ == nullptr) { return cards; }

    for (const auto& pc : collectKnownPcs(wifi_)) {
        const QString id = pc.id;
        const auto* conn = pc.conn;
        const auto remembered = wifi_->rememberedScreenGrant(id);
        const auto it = records_.constFind(id);
        const bool grantedNow = conn != nullptr && conn->screenGrant().granted;
        const bool grantedEarlier = it != records_.constEnd() && it->grantedThisRun;
        const bool rememberedGranted = remembered.has_value() && remembered->granted;
        if (!dish::screen::shouldShowPlayCard(grantedNow, grantedEarlier, rememberedGranted)) {
            continue;
        }

        const auto snap = buildSnapshot(id);
        const auto status = dish::screen::playStatusFor(snap, /*isDesktop=*/true);
        const auto actions = dish::screen::playCardActionsFor(snap, /*isDesktop=*/true);

        const QList<models::ScreenAppDto> apps =
            (it != records_.constEnd() && it->hasScreenState && !it->lastState.apps.isEmpty())
                ? it->lastState.apps
                : (it != records_.constEnd() ? it->rememberedApps : QList<models::ScreenAppDto>{});

        const QString currentAppId =
            (it != records_.constEnd() && it->hasScreenState && it->lastState.app.has_value() &&
             dish::screen::effectiveVideoOn(snap) != dish::screen::PlaceOn::None)
                ? it->lastState.app->id
                : QString();

        const bool showRunningDots =
            snap.connection == dish::screen::PcConnectionIssue::Connected ||
            snap.connection == dish::screen::PcConnectionIssue::Faltering;

        QVariantList tiles;
        const int maxSlots = 3;
        const bool overflow = apps.size() > maxSlots;
        const int directCount = overflow ? (maxSlots - 1) : static_cast<int>(apps.size());
        for (int i = 0; i < directCount; ++i) {
            const auto& app = apps[i];
            const bool isClosing = it != records_.constEnd() && it->closingAppId.has_value() &&
                                   *it->closingAppId == app.id;
            QVariantMap tile;
            tile.insert(QStringLiteral("appId"), app.id);
            tile.insert(QStringLiteral("name"), localizedAppName(app));
            tile.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
            tile.insert(QStringLiteral("running"),
                        showRunningDots && !isDesktopApp(app) && app.running);
            tile.insert(QStringLiteral("closing"), isClosing);
            tile.insert(QStringLiteral("selected"),
                        !currentAppId.isEmpty() && currentAppId == app.id);
            tile.insert(QStringLiteral("allApps"), false);
            const bool cachedThumb = artCache_ != nullptr &&
                                     artCache_->hasCachedArt(id, app.id, QStringLiteral("cover"));
            tile.insert(QStringLiteral("hasArt"), cachedThumb);
            tile.insert(QStringLiteral("artUrl"),
                        cachedThumb ? artCache_->imageUrl(id, app.id, QStringLiteral("cover"))
                                    : QString());
            tiles.push_back(tile);
        }
        if (overflow) {
            bool hiddenRunning = false;
            bool hiddenSelected = false;
            for (int i = directCount; i < apps.size(); ++i) {
                if (showRunningDots && !isDesktopApp(apps[i]) && apps[i].running) {
                    hiddenRunning = true;
                }
                if (!currentAppId.isEmpty() && currentAppId == apps[i].id) {
                    hiddenSelected = true;
                }
            }
            QVariantMap allTile;
            allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
            allTile.insert(QStringLiteral("name"), tr("All apps"));
            allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
            allTile.insert(QStringLiteral("running"), hiddenRunning);
            allTile.insert(QStringLiteral("closing"), false);
            allTile.insert(QStringLiteral("selected"), hiddenSelected);
            allTile.insert(QStringLiteral("allApps"), true);
            tiles.push_back(allTile);
        }

        bool fixTonal = false;
        const QString fixText = formatFixLabel(status.kind, fixTonal);

        QVariantMap card;
        card.insert(QStringLiteral("connectionId"), id);
        card.insert(QStringLiteral("name"), pc.name);
        card.insert(QStringLiteral("kindLabel"), tr("Satellite"));
        card.insert(QStringLiteral("address"), pc.address);
        card.insert(QStringLiteral("glyphName"),
                    pc.live ? QStringLiteral("satellite-connected") : QStringLiteral("satellite"));
        card.insert(QStringLiteral("statusText"), formatStatusText(status));
        card.insert(QStringLiteral("statusTone"), statusToneString(status.markTone));
        card.insert(QStringLiteral("statusSpinner"),
                    status.mark == dish::screen::PlayStatusMark::Spinner);
        card.insert(QStringLiteral("tilesEnabled"), status.tilesEnabled);
        card.insert(QStringLiteral("tiles"), tiles);
        card.insert(QStringLiteral("showSoundHere"), actions.showSoundHere);
        card.insert(QStringLiteral("soundHereOn"), actions.soundHereActive);
        card.insert(QStringLiteral("soundHereDisabled"), actions.soundNotSupported);
        card.insert(QStringLiteral("soundOffEverywhere"), actions.soundOffEverywhere);
        card.insert(QStringLiteral("showStop"), actions.showStop);
        card.insert(QStringLiteral("actionsEnabled"),
                    actions.stopEnabled || actions.soundHereEnabled);
        card.insert(QStringLiteral("fixText"), fixText);
        card.insert(QStringLiteral("fixAction"), formatFixAction(status.kind));
        card.insert(QStringLiteral("fixFilled"), fixTonal);
        const auto videoPlace = dish::screen::effectiveVideoOn(snap);
        card.insert(QStringLiteral("showingHere"),
                    isSatellitePlayOpen() && activeStream_->connectionId == id);
        card.insert(QStringLiteral("canShowHere"),
                    snap.connection == dish::screen::PcConnectionIssue::Connected &&
                        snap.screenGranted &&
                        (videoPlace == dish::screen::PlaceOn::Other ||
                         videoPlace == dish::screen::PlaceOn::Cast));
        card.insert(QStringLiteral("canSoundWithScreen"),
                    snap.connection == dish::screen::PcConnectionIssue::Connected &&
                        actions.soundOffEverywhere && !actions.soundNotSupported);
        card.insert(QStringLiteral("videoOn"), it != records_.constEnd() && it->hasScreenState
                                                   ? it->lastState.video.on
                                                   : QStringLiteral("none"));
        card.insert(QStringLiteral("castName"), QString::fromStdString(snap.videoCastName));
        card.insert(QStringLiteral("castTargetId"), QString::fromStdString(snap.videoCastTarget));
        card.insert(QStringLiteral("castSentBySelf"), snap.videoCastSentBySelf);
        card.insert(QStringLiteral("castOverlayMode"), castOverlayModeFor(id));
        card.insert(QStringLiteral("supportsMultiStream"), supportsMultiStream(id));
        card.insert(QStringLiteral("activeStreamCount"),
                    it != records_.constEnd() ? static_cast<int>(it->multiStreams.size()) : 0);
        card.insert(QStringLiteral("isMoonlight"), false);
        card.insert(QStringLiteral("canWake"), !pc.live && !wifi_->macAddressFor(id).isEmpty());
        card.insert(QStringLiteral("waking"), isWakingPc(id));
        cards.push_back(card);
    }

    // D-98: Promote paired Moonlight / Apollo / Vibepollo / Sunshine / Wolf /
    // Punktfunk hosts to first-class Play Cards on Home with honest capability
    // adaptation (no Cast `Show on` and no standalone `Sound here`).
    if (moonlight_ != nullptr) {
        QSet<QString> satIps;
        for (const auto& pc : collectKnownPcs(wifi_)) {
            if (!pc.address.isEmpty()) { satIps.insert(pc.address); }
        }
        for (const auto& mrow : moonlight_->rows()) {
            if (!mrow.paired) { continue; }
            // LAN IP deduplication: if Satellite already shows a Play Card on
            // the same LAN IP, keep ONE PC card on Home.
            if (!mrow.address.isEmpty() && satIps.contains(mrow.address)) { continue; }
            const auto mapps = moonlight_->apps(mrow.uuid);
            QVariantList tiles;
            const int maxSlots = 3;
            const bool overflow = mapps.size() > maxSlots;
            const int directCount = overflow ? (maxSlots - 1) : static_cast<int>(mapps.size());
            for (int i = 0; i < directCount; ++i) {
                QVariantMap tile;
                tile.insert(QStringLiteral("appId"), mapps[i].id);
                tile.insert(QStringLiteral("name"), mapps[i].title);
                tile.insert(QStringLiteral("glyph"),
                            mapps[i].title.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) ==
                                    0
                                ? QStringLiteral("app-desktop")
                                : QStringLiteral("app"));
                tile.insert(QStringLiteral("running"), false);
                tile.insert(QStringLiteral("closing"), false);
                tile.insert(QStringLiteral("selected"), isMoonlightPlayOpen() &&
                                                            activeMoonlightHostUuid_ == mrow.uuid &&
                                                            activeMoonlightAppId_ == mapps[i].id);
                tile.insert(QStringLiteral("allApps"), false);
                const bool cachedThumb =
                    artCache_ != nullptr &&
                    artCache_->hasCachedArt(mrow.uuid, mapps[i].id, QStringLiteral("cover"));
                tile.insert(QStringLiteral("hasArt"), cachedThumb);
                tile.insert(QStringLiteral("artUrl"),
                            cachedThumb ? artCache_->imageUrl(mrow.uuid, mapps[i].id,
                                                              QStringLiteral("cover"))
                                        : QString());
                tiles.push_back(tile);
            }
            if (tiles.isEmpty()) {
                QVariantMap desktopTile;
                desktopTile.insert(QStringLiteral("appId"),
                                   mrow.lastAppId.isEmpty() ? QStringLiteral("1") : mrow.lastAppId);
                desktopTile.insert(QStringLiteral("name"),
                                   mrow.lastAppName.isEmpty() ? tr("Desktop") : mrow.lastAppName);
                desktopTile.insert(QStringLiteral("glyph"), QStringLiteral("app-desktop"));
                desktopTile.insert(QStringLiteral("running"), false);
                desktopTile.insert(QStringLiteral("closing"), false);
                desktopTile.insert(QStringLiteral("selected"),
                                   isMoonlightPlayOpen() && activeMoonlightHostUuid_ == mrow.uuid);
                desktopTile.insert(QStringLiteral("allApps"), false);
                tiles.push_back(desktopTile);
            } else if (overflow) {
                QVariantMap allTile;
                allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
                allTile.insert(QStringLiteral("name"), tr("All apps"));
                allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
                allTile.insert(QStringLiteral("running"), false);
                allTile.insert(QStringLiteral("closing"), false);
                allTile.insert(QStringLiteral("selected"), false);
                allTile.insert(QStringLiteral("allApps"), true);
                tiles.push_back(allTile);
            }

            QString kindLabel = tr("Moonlight host");
            if (mrow.vendor == QLatin1String("apollo")) {
                kindLabel = QStringLiteral("Apollo");
            } else if (mrow.vendor == QLatin1String("vibepollo")) {
                kindLabel = QStringLiteral("Vibepollo");
            } else if (mrow.vendor == QLatin1String("sunshine")) {
                kindLabel = QStringLiteral("Sunshine");
            } else if (mrow.vendor == QLatin1String("wolf")) {
                kindLabel = QStringLiteral("Wolf");
            } else if (mrow.vendor == QLatin1String("punktfunk")) {
                kindLabel = QStringLiteral("Punktfunk");
            }

            const bool showingHere = isMoonlightPlayOpen() && activeMoonlightHostUuid_ == mrow.uuid;
            QVariantMap card;
            card.insert(QStringLiteral("connectionId"), mrow.uuid);
            card.insert(QStringLiteral("name"), mrow.name);
            card.insert(QStringLiteral("kindLabel"), kindLabel);
            card.insert(QStringLiteral("address"), mrow.address);
            card.insert(QStringLiteral("glyphName"), QStringLiteral("satellite"));
            card.insert(QStringLiteral("statusText"),
                        showingHere ? tr("Showing here")
                                    : (mrow.discovered ? tr("Ready") : tr("Saved")));
            card.insert(QStringLiteral("statusTone"),
                        showingHere ? QStringLiteral("primary")
                                    : (mrow.discovered ? QStringLiteral("success")
                                                       : QStringLiteral("muted")));
            card.insert(QStringLiteral("statusSpinner"), false);
            card.insert(QStringLiteral("tilesEnabled"), true);
            card.insert(QStringLiteral("tiles"), tiles);
            card.insert(QStringLiteral("showSoundHere"), false);
            card.insert(QStringLiteral("soundHereOn"), false);
            card.insert(QStringLiteral("soundHereDisabled"), false);
            card.insert(QStringLiteral("soundOffEverywhere"), false);
            card.insert(QStringLiteral("showStop"), showingHere);
            card.insert(QStringLiteral("actionsEnabled"), showingHere);
            card.insert(QStringLiteral("fixText"), QString());
            card.insert(QStringLiteral("fixAction"), QString());
            card.insert(QStringLiteral("fixFilled"), false);
            card.insert(QStringLiteral("showingHere"), showingHere);
            card.insert(QStringLiteral("canShowHere"), false);
            card.insert(QStringLiteral("canSoundWithScreen"), false);
            card.insert(QStringLiteral("isMoonlight"), true);
            card.insert(QStringLiteral("canWake"), !mrow.discovered && !mrow.macAddress.isEmpty());
            card.insert(QStringLiteral("waking"), isWakingPc(mrow.uuid));
            cards.push_back(card);
        }
    }

    return cards;
}

QVariantMap ScreenSessionManager::screenSectionFor(const QString& connectionId) const {
    QVariantMap out;
    if (wifi_ == nullptr || connectionId.isEmpty()) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    const auto snap = buildSnapshot(connectionId);
    const auto verdict = dish::screen::screenGrantVerdictFor(snap);
    const auto status = dish::screen::playStatusFor(snap, /*isDesktop=*/true);
    const auto it = records_.constFind(connectionId);

    out.insert(QStringLiteral("visible"), true);

    QString screenWord;
    QString screenHint;
    bool allowed = false;
    switch (verdict) {
    case dish::screen::ScreenGrantVerdict::Allowed:
        screenWord = tr("Allowed");
        allowed = true;
        break;
    case dish::screen::ScreenGrantVerdict::OffOnPc:
        screenWord = tr("Screen off on the PC");
        screenHint = tr("Turn on “Allow screen and sound” in Satellite on the PC.");
        break;
    case dish::screen::ScreenGrantVerdict::NotSupported:
        screenWord = tr("Screen not supported");
        screenHint = tr("Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NotAvailable:
        screenWord = tr("Screen not available");
        screenHint = tr("Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NeedsUpdate:
        screenWord = tr("Needs Satellite %1 or later").arg(proto::kProtocolVersionScreen);
        break;
    case dish::screen::ScreenGrantVerdict::NotConnected:
        screenWord = snap.hasPendingStart ? tr("Starting…") : tr("Not available");
        break;
    }

    out.insert(QStringLiteral("allowed"), allowed);
    out.insert(QStringLiteral("tilesEnabled"), status.tilesEnabled);
    out.insert(QStringLiteral("screenWord"), screenWord);
    out.insert(QStringLiteral("screenHint"), screenHint);

    const bool showExtraStatus = allowed && status.kind != dish::screen::PlayStatusKind::Ready;
    out.insert(QStringLiteral("statusText"),
               showExtraStatus ? formatStatusText(status) : QString());
    out.insert(QStringLiteral("statusTone"), statusToneString(status.markTone));

    const PcRecord* rec = it != records_.constEnd() ? &(*it) : nullptr;
    const QList<models::ScreenAppDto> apps =
        (rec != nullptr && rec->hasScreenState && !rec->lastState.apps.isEmpty())
            ? rec->lastState.apps
            : (rec != nullptr ? rec->rememberedApps : QList<models::ScreenAppDto>{});
    QString currentAppId;
    if (rec != nullptr && rec->hasScreenState && rec->lastState.app.has_value() &&
        dish::screen::effectiveVideoOn(snap) != dish::screen::PlaceOn::None) {
        currentAppId = rec->lastState.app->id;
    }

    const QString closingId = rec != nullptr ? rec->closingAppId.value_or(QString()) : QString();
    const QString stillRunningId =
        rec != nullptr ? rec->stillRunningAppId.value_or(QString()) : QString();

    QVariantList appRows;
    for (const auto& app : apps) {
        const bool isClosing = !closingId.isEmpty() && closingId == app.id;
        const bool isStillRunning =
            (!stillRunningId.isEmpty() && stillRunningId == app.id) ||
            (app.running && app.closeState == QLatin1String("stillRunning"));
        QVariantMap row;
        row.insert(QStringLiteral("appId"), app.id);
        row.insert(QStringLiteral("name"), localizedAppName(app));
        row.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
        row.insert(QStringLiteral("running"), allowed && !isDesktopApp(app) && app.running);
        row.insert(QStringLiteral("closing"), isClosing);
        row.insert(QStringLiteral("stillRunning"),
                   allowed && !isDesktopApp(app) && app.running && isStillRunning);
        row.insert(QStringLiteral("canClose"),
                   allowed && !isDesktopApp(app) && app.running && !isClosing && !isStillRunning);
        row.insert(QStringLiteral("canForceClose"),
                   allowed && !isDesktopApp(app) && app.running && isStillRunning);
        row.insert(QStringLiteral("selected"),
                   allowed && !currentAppId.isEmpty() && currentAppId == app.id);
        appRows.push_back(row);
    }
    out.insert(QStringLiteral("apps"), appRows);

    const auto videoOn = dish::screen::effectiveVideoOn(snap);
    QString currentShowOn = QStringLiteral("none");
    if (videoOn == dish::screen::PlaceOn::Self) {
        currentShowOn = QStringLiteral("self");
    } else if (videoOn == dish::screen::PlaceOn::Other) {
        currentShowOn = QStringLiteral("other");
    } else if (videoOn == dish::screen::PlaceOn::Cast && it != records_.constEnd()) {
        currentShowOn = it->lastState.video.target;
    }
    out.insert(QStringLiteral("currentShowOn"), currentShowOn);
    out.insert(QStringLiteral("castName"), QString::fromStdString(snap.videoCastName));
    out.insert(QStringLiteral("castSentBySelf"), snap.videoCastSentBySelf);
    out.insert(QStringLiteral("scanningTargets"), it != records_.constEnd() && it->scanningTargets);

    QVariantList targetRows;
    if (it != records_.constEnd()) {
        for (const auto& t : it->castTargets.targets) {
            if (t.isAudioOnly()) { continue; }
            QVariantMap trRow;
            trRow.insert(QStringLiteral("id"), t.id);
            trRow.insert(QStringLiteral("name"), t.name);
            trRow.insert(QStringLiteral("model"), t.model);
            trRow.insert(QStringLiteral("kind"), t.kind);
            trRow.insert(QStringLiteral("capabilityTier"), t.capabilityTier);
            if (t.nativeDish.has_value()) {
                trRow.insert(QStringLiteral("hasNativeDish"), true);
                trRow.insert(QStringLiteral("nativeDishDeviceId"), t.nativeDish->deviceId);
                trRow.insert(QStringLiteral("nativeDishName"), t.nativeDish->name);
                trRow.insert(QStringLiteral("nativeDishOnline"), t.nativeDish->online);
                trRow.insert(QStringLiteral("nativeDishPlatform"), t.nativeDish->platform);
            } else {
                trRow.insert(QStringLiteral("hasNativeDish"), false);
            }
            targetRows.push_back(trRow);
        }
    }
    out.insert(QStringLiteral("targets"), targetRows);
    out.insert(QStringLiteral("castOverlayMode"), castOverlayModeFor(connectionId));
    out.insert(QStringLiteral("supportsMultiStream"), supportsMultiStream(connectionId));
    out.insert(QStringLiteral("multiStream"), multiStreamStateFor(connectionId));

    const bool soundSupported = !snap.hostSoundKnown || snap.hostSoundSupported;
    out.insert(QStringLiteral("soundSupported"), soundSupported);
    QString currentSound = QStringLiteral("picture");
    if (snap.audioRoute == dish::screen::AudioRoute::Off) {
        currentSound = QStringLiteral("none");
    } else if (snap.audioRoute == dish::screen::AudioRoute::Device) {
        const auto aOn = dish::screen::effectiveAudioOn(snap);
        if (aOn == dish::screen::PlaceOn::Self) {
            currentSound = QStringLiteral("self");
        } else if (aOn == dish::screen::PlaceOn::Other) {
            currentSound = QStringLiteral("other");
        }
    }
    out.insert(QStringLiteral("currentSound"), currentSound);
    out.insert(QStringLiteral("offerSoundHere"), videoOn != dish::screen::PlaceOn::Self);
    out.insert(QStringLiteral("offerSoundOff"), videoOn != dish::screen::PlaceOn::None);

    const bool showingHere = isSatellitePlayOpen() && activeStream_->connectionId == connectionId;
    out.insert(QStringLiteral("showingHere"), showingHere);
    out.insert(QStringLiteral("pictureStats"), showingHere ? playSurfaceStats() : QString());

    // D-95 read-only Host pipeline projection (omitted cleanly on pre-D-95 Satellites).
    dish::screen::HostPipelineInput pipeIn;
    pipeIn.capsHostSoundSupported = soundSupported;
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
    if (it != records_.constEnd() && it->hasScreenState) {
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
    const dish::screen::HostPipelineDecision pipeDec = dish::screen::deriveHostPipeline(pipeIn);
    out.insert(QStringLiteral("hostPipelineVisible"), pipeDec.visible);
    out.insert(QStringLiteral("hostPipelineDisplay"), pipelineDisplayToken(pipeDec.displayKind));
    out.insert(QStringLiteral("hostPipelineHdr"), pipelineDynamicRangeToken(pipeDec.dynamicRange));
    out.insert(QStringLiteral("hostPipelineSound"), pipelineSoundToken(pipeDec.soundKind));
    out.insert(QStringLiteral("hostPipelineSoftwareEncoder"), pipeDec.softwareEncoder);

    return out;
}

void ScreenSessionManager::notifyBindingsMade(const QString& connectionId,
                                              const std::vector<BoundPadRecord>& boundPads) {
    if (notifications_ == nullptr || boundPads.empty()) { return; }
    const QString pcName = pcDisplayName(connectionId);
    const QString message =
        boundPads.size() == 1U
            ? tr("%1 bound to %2").arg(boundPads[0].name, pcName)
            : tr("%n controller(s) bound to %1", "", static_cast<int>(boundPads.size()))
                  .arg(pcName);
    std::vector<QString> ids;
    ids.reserve(boundPads.size());
    for (const auto& p : boundPads) { ids.push_back(p.slotId); }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.bindingsMade");
    n.severity = models::DishNotification::Severity::Info;
    n.message = message;
    n.actionLabel = tr("Undo");
    notifications_->postActionable(std::move(n), [this, ids = std::move(ids)] {
        if (hooks_.unbindPads) { hooks_.unbindPads(ids); }
    });
}

void ScreenSessionManager::notifySoundEnding(dish::screen::SoundEndNotice notice) {
    if (notice == dish::screen::SoundEndNotice::None) { return; }
    if (!mainWindowVisible_) {
        pendingSoundEndNotice_ = notice;
        pendingSoundEndAtMs_ = steadyNowMs();
        return;
    }
    postSoundEndingToast(notice);
}

void ScreenSessionManager::postSoundEndingToast(dish::screen::SoundEndNotice notice) {
    if (notifications_ == nullptr || notice == dish::screen::SoundEndNotice::None) { return; }
    QString text;
    switch (notice) {
    case dish::screen::SoundEndNotice::None:
        return;
    case dish::screen::SoundEndNotice::TakenOver:
        text = tr("Another device took the sound");
        break;
    case dish::screen::SoundEndNotice::CouldNotPlay:
        text = tr("Couldn’t play the sound");
        break;
    case dish::screen::SoundEndNotice::ConnectionLost:
        text = tr("Sound connection lost");
        break;
    case dish::screen::SoundEndNotice::Stopped:
        text = tr("Sound stopped");
        break;
    }
    models::DishNotification n;
    n.kind = QStringLiteral("screen.soundEnded");
    n.severity = models::DishNotification::Severity::Info;
    n.message = std::move(text);
    notifications_->post(std::move(n));
}

// ── D-100 Steam Deck / Linux Sleep/Resume Auto-Reconnect ─────────────────────
void ScreenSessionManager::prepareForSleep() {
    sleepResumeActive_ = false;
    sleepResumeConnId_.clear();
    sleepResumeAppId_.clear();
    sleepResumeWasMoonlight_ = false;

    if (isMoonlightPlayOpen()) {
        sleepResumeConnId_ = activeMoonlightHostUuid_;
        sleepResumeAppId_ = activeMoonlightAppId_;
        sleepResumeWasMoonlight_ = true;
        activeMoonlightHostUuid_.clear();
        if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
        frameExchange_.clear();
        Q_EMIT stateChanged();
        return;
    }
    if (activeStream_ != nullptr && activeStream_->hasVideo) {
        sleepResumeConnId_ = activeStream_->connectionId;
        if (const auto it = records_.constFind(sleepResumeConnId_);
            it != records_.constEnd() && it->hasScreenState) {
            if (const auto& app = it->lastState.app; app.has_value()) {
                sleepResumeAppId_ = app->id;
            }
        }
        const QString connId = sleepResumeConnId_;
        stopActiveStream(true);
        if (wifi_ != nullptr) {
            models::ScreenWriteRequest stopReq;
            stopReq.video = QStringLiteral("none");
            wifi_->writeScreen(connId, stopReq, uiAcceptLanguage(),
                               [](const models::ScreenResponse&) {});
        }
        Q_EMIT stateChanged();
    }
}

void ScreenSessionManager::resumeFromSleep() {
    if (sleepResumeConnId_.isEmpty()) { return; }
    sleepResumeActive_ = true;
    sleepResumeUntilMs_ = steadyNowMs() + 12'000LL;
    if (sleepResumeWasMoonlight_) {
        const QString uuid = sleepResumeConnId_;
        const QString appId = sleepResumeAppId_;
        if (moonlight_ != nullptr) {
            if (const auto row = moonlight_->row(uuid);
                row.has_value() && !row->macAddress.isEmpty()) {
                connection::sendWakeOnLanPacket(row->macAddress, row->address);
            }
            sleepResumeActive_ = false;
            sleepResumeConnId_.clear();
            sleepResumeAppId_.clear();
            playMoonlightApp(uuid, appId);
        }
    } else if (wifi_ != nullptr) {
        const QString mac = wifi_->macAddressFor(sleepResumeConnId_);
        if (!mac.isEmpty()) {
            const auto srv = wifi_->resolveKnownServer(sleepResumeConnId_);
            connection::sendWakeOnLanPacket(mac, srv.has_value() ? srv->ip : QString());
        }
        const auto* conn = wifi_->get(sleepResumeConnId_);
        if (conn != nullptr && conn->state() == net::SessionState::Live) {
            const QString id = sleepResumeConnId_;
            const QString app =
                sleepResumeAppId_.isEmpty() ? QStringLiteral("desktop") : sleepResumeAppId_;
            sleepResumeActive_ = false;
            sleepResumeConnId_.clear();
            sleepResumeAppId_.clear();
            playApp(id, app);
        }
    }
    Q_EMIT stateChanged();
}

// ── D-101 Wake-on-LAN & Remote Sleep ─────────────────────────────────────────
bool ScreenSessionManager::canWakePc(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    if (wifi_ != nullptr && !wifi_->macAddressFor(connectionId).isEmpty()) { return true; }
    if (moonlight_ != nullptr) {
        if (const auto row = moonlight_->row(connectionId);
            row.has_value() && !row->macAddress.isEmpty()) {
            return true;
        }
    }
    return false;
}

bool ScreenSessionManager::isWakingPc(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    return it != records_.constEnd() && it->wakingUntilMs > steadyNowMs();
}

bool ScreenSessionManager::wakePc(const QString& connectionId, const QString& andPlayAppId) {
    QString mac;
    QString ip;
    if (wifi_ != nullptr) {
        mac = wifi_->macAddressFor(connectionId);
        if (const auto srv = wifi_->resolveKnownServer(connectionId)) { ip = srv->ip; }
    }
    if (mac.isEmpty() && moonlight_ != nullptr) {
        if (const auto row = moonlight_->row(connectionId)) {
            mac = row->macAddress;
            ip = row->address;
        }
    }
    if (mac.isEmpty()) { return false; }
    if (!connection::sendWakeOnLanPacket(mac, ip)) { return false; }

    PcRecord& rec = records_[connectionId];
    rec.wakingUntilMs = steadyNowMs() + 35'000LL;
    if (!andPlayAppId.isEmpty()) { rec.wakePlayAppId = andPlayAppId; }
    if (wifi_ != nullptr) {
        if (const auto srv = wifi_->resolveKnownServer(connectionId)) {
            wifi_->connectTo(*srv, net::ConnectIntent::UserInitiated);
        }
    }
    Q_EMIT stateChanged();
    return true;
}

bool ScreenSessionManager::putPcToSleep(const QString& connectionId) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return false; }
    if (activeStream_ != nullptr && activeStream_->connectionId == connectionId) {
        stopActiveStream(true);
    }
    return wifi_->putHostToSleep(connectionId, [this](int status, bool reachable, const QString&) {
        if (notifications_ != nullptr) {
            models::DishNotification n;
            n.kind = QStringLiteral("host.sleep");
            if (reachable && status >= 200 && status <= 299) {
                n.severity = models::DishNotification::Severity::Info;
                n.message = tr("Putting the PC to sleep.");
            } else if (status == 403) {
                n.severity = models::DishNotification::Severity::Warn;
                n.message = tr("Allow remote sleep in Satellite on the PC first.");
            } else {
                n.severity = models::DishNotification::Severity::Error;
                n.message = tr("Couldn’t put the PC to sleep.");
            }
            notifications_->post(std::move(n));
        }
        Q_EMIT stateChanged();
    });
}

// ── D-103 Display Probing & 3-Tier Stream Settings Cascade ───────────────────
void ScreenSessionManager::hookScreenSignals(QScreen* screen) {
    if (screen == nullptr) { return; }
    QObject::connect(screen, &QScreen::refreshRateChanged, this,
                     &ScreenSessionManager::onDisplayTopologyChanged, Qt::UniqueConnection);
    QObject::connect(screen, &QScreen::geometryChanged, this,
                     &ScreenSessionManager::onDisplayTopologyChanged, Qt::UniqueConnection);
}

void ScreenSessionManager::onDisplayTopologyChanged() {
    invalidateDisplayColorProbeCache();
    Q_EMIT displayCapabilitiesChanged();
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::setActivePlayScreen(QScreen* screen) {
    if (activePlayScreen_.data() == screen) { return; }
    activePlayScreen_ = screen;
    hookScreenSignals(screen);
    onDisplayTopologyChanged();
}

dish::screen::DisplayProbeSnapshot ScreenSessionManager::currentDisplayProbe() const {
    const DisplayColorProbeInfo probe = probeDisplayColorForScreen(activePlayScreen_.data());
    dish::screen::DisplayProbeSnapshot snap;
    snap.width = probe.width;
    snap.height = probe.height;
    snap.refreshHz = probe.refreshHz;
    snap.hdr10 = probe.hdr10;
    snap.maxLuminanceNits = probe.maxLuminanceNits;
    snap.av1Supported = videoCaps_.supports(VideoCodecId::Av1);
    snap.hevcSupported = videoCaps_.supports(VideoCodecId::Hevc);
    snap.hdr10DecodeSupported = videoCaps_.hdr10Supported(VideoCodecId::Hevc) ||
                                videoCaps_.hdr10Supported(VideoCodecId::Av1);
    for (const auto& c : videoCaps_.codecs) {
        if (c.chroma444) {
            snap.chroma444Supported = true;
            break;
        }
    }
    snap.maxAudioChannels = 8;
    return snap;
}

QString ScreenSessionManager::resolvedAutoDisplaySummary() const {
    return tr("Auto (%1)")
        .arg(
            QString::fromStdString(dish::screen::formatDisplayProbeSummary(currentDisplayProbe())));
}

std::optional<models::HostScreenCapabilitiesDto>
ScreenSessionManager::hostScreenCapsFor(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return std::nullopt; }
    const auto* conn = wifi_->get(pcId);
    if (conn == nullptr) { return std::nullopt; }
    const auto& optCaps = conn->lastCapabilities();
    if (!optCaps.has_value() || !optCaps->hasHostScreen) { return std::nullopt; }
    return optCaps->hostScreenDetail;
}

QVariantMap ScreenSessionManager::hostStreamCapabilitiesFor(const QString& pcId) const {
    QVariantMap out;
    const auto optScr = hostScreenCapsFor(pcId);
    if (!optScr.has_value() || !optScr->hasD103Metadata) {
        out.insert(QStringLiteral("known"), false);
        out.insert(QStringLiteral("liveReconfigureSupported"), true);
        return out;
    }
    const auto& scr = *optScr;
    int maxEncW = 0;
    int maxEncH = 0;
    for (const auto& enc : scr.encoders) {
        if (enc.maxWidth > maxEncW) { maxEncW = enc.maxWidth; }
        if (enc.maxHeight > maxEncH) { maxEncH = enc.maxHeight; }
    }
    out.insert(QStringLiteral("known"), true);
    out.insert(QStringLiteral("codecs"), scr.codecs);
    out.insert(QStringLiteral("chroma444"), scr.chroma444);
    out.insert(QStringLiteral("pyrowave"), scr.pyrowave);
    out.insert(QStringLiteral("hdr10Supported"), scr.hdr10Supported);
    out.insert(QStringLiteral("virtualDisplayMaxWidth"), scr.virtualDisplayMaxWidth);
    out.insert(QStringLiteral("virtualDisplayMaxHeight"), scr.virtualDisplayMaxHeight);
    out.insert(QStringLiteral("virtualDisplayMaxRefreshHz"), scr.virtualDisplayMaxRefreshHz);
    out.insert(QStringLiteral("physicalMaxRefreshHz"), scr.physicalMaxRefreshHz);
    out.insert(QStringLiteral("maxEncoderWidth"), maxEncW);
    out.insert(QStringLiteral("maxEncoderHeight"), maxEncH);
    out.insert(QStringLiteral("liveReconfigureSupported"), scr.liveReconfigureSupported);
    out.insert(QStringLiteral("pacingModes"), scr.pacingModes);
    return out;
}

QString ScreenSessionManager::currentPlayAppId() const {
    if (isMoonlightPlayOpen()) { return activeMoonlightAppId_; }
    if (activeStream_ != nullptr) {
        if (const auto it = records_.constFind(activeStream_->connectionId);
            it != records_.constEnd() && it->hasScreenState) {
            if (const auto& app = it->lastState.app; app.has_value()) { return app->id; }
        }
        return activeStreamAppId_;
    }
    if (sleepResumeActive_) { return sleepResumeAppId_; }
    return {};
}

dish::screen::StreamQuickSettings ScreenSessionManager::quickSettings() const {
    return quickSettingsStore_ != nullptr ? quickSettingsStore_->current()
                                          : dish::screen::StreamQuickSettings{};
}

dish::screen::ResolvedStreamSettings
ScreenSessionManager::resolvedStreamSettingsFor(const QString& pcId, const QString& appId,
                                                bool includeLive) const {
    const auto display = currentDisplayProbe();
    const auto liveOpt = includeLive ? liveSessionOverride_ : std::nullopt;
    if (quickSettingsStore_ != nullptr) {
        return quickSettingsStore_->resolve(display, pcId, appId, liveOpt);
    }
    return dish::screen::resolveStreamSettings(display, dish::screen::StreamQuickSettings{},
                                               std::nullopt, std::nullopt, liveOpt);
}

std::optional<dish::screen::StreamSettingsOverride>
ScreenSessionManager::pcStreamOverride(const QString& pcId) const {
    return quickSettingsStore_ != nullptr ? quickSettingsStore_->pcOverride(pcId) : std::nullopt;
}

void ScreenSessionManager::setPcStreamOverride(
    const QString& pcId, const dish::screen::StreamSettingsOverride& overrideVal) {
    if (quickSettingsStore_ == nullptr || pcId.isEmpty()) { return; }
    quickSettingsStore_->setPcOverride(pcId, overrideVal);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::resetPcStreamOverride(const QString& pcId) {
    if (quickSettingsStore_ == nullptr || pcId.isEmpty()) { return; }
    quickSettingsStore_->resetPcOverride(pcId);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

bool ScreenSessionManager::hasPcStreamOverride(const QString& pcId) const {
    return quickSettingsStore_ != nullptr && quickSettingsStore_->hasPcOverride(pcId);
}

std::optional<dish::screen::StreamSettingsOverride>
ScreenSessionManager::gameStreamOverride(const QString& pcId, const QString& appId) const {
    return quickSettingsStore_ != nullptr ? quickSettingsStore_->gameOverride(pcId, appId)
                                          : std::nullopt;
}

void ScreenSessionManager::setGameStreamOverride(
    const QString& pcId, const QString& appId,
    const dish::screen::StreamSettingsOverride& overrideVal) {
    if (quickSettingsStore_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    quickSettingsStore_->setGameOverride(pcId, appId, overrideVal);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::resetGameStreamOverride(const QString& pcId, const QString& appId) {
    if (quickSettingsStore_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    quickSettingsStore_->resetGameOverride(pcId, appId);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

bool ScreenSessionManager::hasGameStreamOverride(const QString& pcId, const QString& appId) const {
    return quickSettingsStore_ != nullptr && quickSettingsStore_->hasGameOverride(pcId, appId);
}

// Dispatches a live mid-stream settings delta onto the active Moonlight or
// Satellite session using D-103 Fast Path 1 (rate/pacing), Fast Path 2
// (in-place picture/HDR/session-mode), or Fast Path 3 (codec/channel switch).
void ScreenSessionManager::dispatchLiveStreamChange(
    const dish::screen::ResolvedStreamSettings& before,
    const dish::screen::ResolvedStreamSettings& after) {
    const bool mlOpen = isMoonlightPlayOpen();
    const bool satOpen = isSatellitePlayOpen();
    if (!mlOpen && !satOpen) { return; }

    const auto path =
        dish::screen::classifyLiveReconfigurePath(before.effective, after.effective, mlOpen);
    if (path == dish::screen::LiveReconfigurePath::None) { return; }

    // Moonlight live path: update local input mode immediately and trigger
    // /resume + RTSP ANNOUNCE renegotiation when video/audio/HDR params change.
    if (mlOpen && moonlight_ != nullptr) {
        if (after.effective.sessionMode != before.effective.sessionMode) {
            if (after.effective.sessionMode == dish::screen::SessionModePreference::Desktop) {
                playInputMode_ = QStringLiteral("desktop");
                playInputModeUserOverride_ = true;
            } else if (after.effective.sessionMode == dish::screen::SessionModePreference::Game) {
                playInputMode_ = QStringLiteral("game");
                playInputModeUserOverride_ = true;
            } else {
                playInputModeUserOverride_ = false;
                playInputMode_ = (activeMoonlightAppName_.compare(QLatin1String("Desktop"),
                                                                  Qt::CaseInsensitive) == 0)
                                     ? QStringLiteral("desktop")
                                     : QStringLiteral("game");
            }
        }
        if (path == dish::screen::LiveReconfigurePath::FastPath3) {
            reconfigureStatus_ = QStringLiteral("switching");
            reconfigureNotice_.clear();
            reconfigureStartedMs_ = steadyNowMs();
            const auto cfg = buildMoonlightStreamConfig(after, videoCaps_);
            if (!moonlight_->reconfigurePlayApp(activeMoonlightHostUuid_, cfg)) {
                reconfigureStatus_.clear();
                reconfigureStartedMs_ = 0;
                reconfigureNotice_ = tr("Restart stream to apply.");
                reconfigureNoticeUntilMs_ = steadyNowMs() + kTransientPillNoticeMs;
            }
        }
        Q_EMIT stateChanged();
        return;
    }

    // Satellite live path: synchronize local session input mode, gate against
    // D-103 liveReconfigureSupported, and POST the targeted screen write.
    if (satOpen && wifi_ != nullptr && activeStream_ != nullptr) {
        const QString connId = activeStream_->connectionId;
        if (after.effective.sessionMode != before.effective.sessionMode) {
            if (after.effective.sessionMode == dish::screen::SessionModePreference::Auto) {
                playInputModeUserOverride_ = false;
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
                                        isDesktopApp(a)) {
                                        autoMode = QStringLiteral("desktop");
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
                setPlayInputMode(autoMode, false);
            } else {
                setPlayInputMode(after.effective.sessionMode ==
                                         dish::screen::SessionModePreference::Desktop
                                     ? QStringLiteral("desktop")
                                     : QStringLiteral("game"),
                                 true);
            }
        }

        // Respect Satellite hosts that advertise liveReconfigureSupported=false.
        if (path != dish::screen::LiveReconfigurePath::FastPath1) {
            if (const auto hostCaps = hostScreenCapsFor(connId);
                hostCaps.has_value() && hostCaps->hasD103Metadata &&
                !hostCaps->liveReconfigureSupported) {
                reconfigureStatus_.clear();
                reconfigureStartedMs_ = 0;
                reconfigureNotice_ = tr("Applies on next launch.");
                reconfigureNoticeUntilMs_ = steadyNowMs() + kTransientPillNoticeMs;
                Q_EMIT stateChanged();
                return;
            }
        }

        models::ScreenWriteRequest req =
            buildLiveQuickSettingsWrite(after, after.display.chroma444Supported);

        // Select wire framing and status pill based on D-103 Fast Path tier.
        if (path == dish::screen::LiveReconfigurePath::FastPath1) {
            req.keep = activeStream_->streamId;
        } else if (path == dish::screen::LiveReconfigurePath::FastPath2) {
            req.keep = activeStream_->streamId;
            if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
            const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
            const int port =
                boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
            req.viewer = buildViewerOffer(connId, port);
            reconfigureStatus_ = QStringLiteral("applying");
            reconfigureNotice_.clear();
            reconfigureStartedMs_ = steadyNowMs();
        } else {
            // Fast Path 3 (codec / chroma / audioChannels): omit `keep` and supply
            // viewer offer so Satellite seamlessly negotiates the new codec/channels.
            if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
            const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
            const int port =
                boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
            req.viewer = buildViewerOffer(connId, port);
            reconfigureStatus_ = QStringLiteral("switching");
            reconfigureNotice_.clear();
            reconfigureStartedMs_ = steadyNowMs();
        }

        const bool expectPill = path != dish::screen::LiveReconfigurePath::FastPath1;
        wifi_->writeScreen(connId, req, uiAcceptLanguage(),
                           [this, connId, expectPill](const models::ScreenResponse& resp) {
                               if (expectPill) {
                                   reconfigureStatus_.clear();
                                   reconfigureStartedMs_ = 0;
                               }
                               if (resp.ok()) {
                                   applyScreenResponse(connId, resp, false);
                               } else if (expectPill) {
                                   reconfigureNotice_ = tr("Applies on next launch.");
                                   reconfigureNoticeUntilMs_ =
                                       steadyNowMs() + kTransientPillNoticeMs;
                                   Q_EMIT stateChanged();
                               }
                           });
        Q_EMIT stateChanged();
    }
}

void ScreenSessionManager::setQuickSettings(const dish::screen::StreamQuickSettings& settings) {
    const QString activePc = playSurfaceConnectionId();
    const QString activeApp = currentPlayAppId();
    const auto before = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);
    if (quickSettingsStore_ != nullptr) { quickSettingsStore_->update(settings); }
    const auto after = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);
    dispatchLiveStreamChange(before, after);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::applyLiveStreamSettings(
    const dish::screen::StreamSettingsOverride& patch) {
    const QString activePc = playSurfaceConnectionId();
    const QString activeApp = currentPlayAppId();
    const auto before = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);

    dish::screen::StreamSettingsOverride nextLive =
        liveSessionOverride_.value_or(dish::screen::StreamSettingsOverride{});
    nextLive.mergeFrom(patch);
    liveSessionOverride_ = nextLive;

    const auto after = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);
    dispatchLiveStreamChange(before, after);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

void ScreenSessionManager::resetLiveStreamSettings() {
    const QString activePc = playSurfaceConnectionId();
    const QString activeApp = currentPlayAppId();
    const auto before = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);
    liveSessionOverride_.reset();
    const auto after = resolvedStreamSettingsFor(activePc, activeApp, /*includeLive=*/true);
    dispatchLiveStreamChange(before, after);
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
}

bool ScreenSessionManager::saveLiveSettingsForGame() {
    if (quickSettingsStore_ == nullptr) { return false; }
    const QString pcId = playSurfaceConnectionId();
    const QString appId = currentPlayAppId();
    if (pcId.isEmpty() || appId.isEmpty()) { return false; }
    const auto baseNoGame =
        dish::screen::resolveStreamSettings(currentDisplayProbe(), quickSettingsStore_->global(),
                                            quickSettingsStore_->pcOverride(pcId));
    const auto currentLive = resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true);
    const auto diff = dish::screen::StreamSettingsOverride::diffFromBase(baseNoGame.effective,
                                                                         currentLive.effective);
    quickSettingsStore_->setGameOverride(pcId, appId, diff);
    liveSessionOverride_.reset();
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
    return true;
}

bool ScreenSessionManager::saveLiveSettingsForPc() {
    if (quickSettingsStore_ == nullptr) { return false; }
    const QString pcId = playSurfaceConnectionId();
    if (pcId.isEmpty()) { return false; }
    const auto display = currentDisplayProbe();
    auto clampedGlobal = quickSettingsStore_->global();
    clampedGlobal.clamp();
    // Resolve Global + PC + Live WITHOUT gameOverride so Tier 3 Per-Game
    // overrides for the running game never leak into the Tier 2 PC override.
    const auto pcPlusLive = dish::screen::resolveStreamSettings(
        display, clampedGlobal, quickSettingsStore_->pcOverride(pcId), std::nullopt,
        liveSessionOverride_);
    const auto diff =
        dish::screen::StreamSettingsOverride::diffFromBase(clampedGlobal, pcPlusLive.effective);
    quickSettingsStore_->setPcOverride(pcId, diff);
    liveSessionOverride_.reset();
    Q_EMIT streamSettingsChanged();
    Q_EMIT stateChanged();
    return true;
}

void ScreenSessionManager::lowerBitrateForCongestion() {
    const auto resolved = resolvedStreamSettingsFor(playSurfaceConnectionId(), currentPlayAppId(),
                                                    /*includeLive=*/true);
    const int currentKbps =
        resolved.effective.maxBitrateKbps > 0 ? resolved.effective.maxBitrateKbps : 40000;
    dish::screen::StreamSettingsOverride patch;
    patch.maxBitrateKbps = std::max(5000, currentKbps / 2);
    if (playSurfaceOpen()) {
        applyLiveStreamSettings(patch);
    } else {
        auto qs = quickSettings();
        qs.maxBitrateKbps = *patch.maxBitrateKbps;
        setQuickSettings(qs);
    }
}

void ScreenSessionManager::switchCodecToH264() {
    dish::screen::StreamSettingsOverride patch;
    patch.codec = dish::screen::CodecPreference::H264;
    if (playSurfaceOpen()) {
        applyLiveStreamSettings(patch);
    } else {
        auto qs = quickSettings();
        qs.codec = dish::screen::CodecPreference::H264;
        setQuickSettings(qs);
    }
}

// ── D-99 Game Mode vs. Desktop Mode & Full Desktop Input ─────────────────────
QString ScreenSessionManager::playInputMode() const { return playInputMode_; }

void ScreenSessionManager::setPlayInputMode(const QString& mode, bool userOverride) {
    const QString norm =
        (mode == QLatin1String("desktop")) ? QStringLiteral("desktop") : QStringLiteral("game");
    playInputMode_ = norm;
    playInputModeUserOverride_ = userOverride;
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            const std::uint8_t modeByte = (norm == QLatin1String("desktop"))
                                              ? proto::kSessionModeDesktop
                                              : proto::kSessionModeGame;
            conn->client()->sendSessionMode(modeByte, userOverride
                                                          ? proto::kSessionModeReasonUserOverride
                                                          : proto::kSessionModeReasonAutoApp);
        }
    }
    Q_EMIT stateChanged();
}

void ScreenSessionManager::togglePlayInputMode() {
    setPlayInputMode(playInputMode_ == QLatin1String("game") ? QStringLiteral("desktop")
                                                             : QStringLiteral("game"),
                     true);
}

void ScreenSessionManager::sendPlayKeyEvent(int qtKey, std::uint32_t qtModifiers, bool pressed,
                                            bool autoRepeat, std::uint32_t nativeScanCode) {
    const dish::input::MappedDesktopKey mapped =
        dish::input::mapQtKeyToDesktopKey(qtKey, nativeScanCode);
    const std::uint8_t hidMods = dish::input::qtModifiersToHid(qtModifiers);
    const auto nowUs = static_cast<std::uint32_t>(steadyNowMs() * 1000LL);

    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_);
            s != nullptr && mapped.winVk != 0U) {
            if (pressed) {
                heldMoonlightKeys_.insert(mapped.winVk);
            } else {
                heldMoonlightKeys_.remove(mapped.winVk);
            }
            s->sendKeyboard(pressed, mapped.winVk, dish::input::hidModifiersToMoonlight(hidMods));
        }
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr && mapped.hidUsage != 0U) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            std::uint8_t flags = pressed ? proto::kKeyFlagDown : 0U;
            if (autoRepeat) { flags |= proto::kKeyFlagAutoRepeat; }
            conn->client()->sendKeyboard(mapped.hidUsage, flags, hidMods, ++playInputSeq_, nowUs);
        }
    }
}

void ScreenSessionManager::sendPlayClipboard(const QString& text) {
    if (text.isEmpty()) { return; }
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        sendPlayTextCommit(text);
        return;
    }
    if (activeStream_ == nullptr || wifi_ == nullptr) { return; }
    auto* conn = wifi_->get(activeStream_->connectionId);
    if (conn == nullptr || conn->client() == nullptr) { return; }
    const QByteArray utf8 = text.toUtf8();
    constexpr qsizetype kChunkBytes = 1024;
    const auto totalChunks = static_cast<std::uint16_t>(
        std::min<qsizetype>((utf8.size() + kChunkBytes - 1) / kChunkBytes, 64));
    const std::uint32_t transferId = ++clipboardTransferId_;
    for (std::uint16_t i = 0U; i < totalChunks; ++i) {
        const qsizetype off = static_cast<qsizetype>(i) * kChunkBytes;
        const qsizetype len = std::min(kChunkBytes, utf8.size() - off);
        const std::uint8_t flags = (i + 1U == totalChunks) ? 0x01U : 0x00U;
        conn->client()->sendClipboardChunk(
            transferId, i, totalChunks, flags,
            reinterpret_cast<const std::uint8_t*>(utf8.constData() + off),
            static_cast<std::size_t>(len));
    }
}

void ScreenSessionManager::sendPlayTextCommit(const QString& text) {
    if (text.isEmpty()) { return; }
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) { s->sendUtf8Text(text); }
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            const QByteArray utf8 = text.toUtf8();
            conn->client()->sendText(++playInputSeq_, utf8.constData(),
                                     static_cast<std::size_t>(utf8.size()));
        }
    }
}

void ScreenSessionManager::sendPlayPointerAbs(double normX, double normY, std::uint8_t buttons,
                                              int wheelV, int wheelH) {
    const double cx = std::clamp(normX, 0.0, 1.0);
    const double cy = std::clamp(normY, 0.0, 1.0);
    playPointerButtons_ = buttons;
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) {
            const PictureStats pic = frameExchange_.stats();
            const std::int16_t rw = pic.width > 0U ? static_cast<std::int16_t>(pic.width) : 1920;
            const std::int16_t rh = pic.height > 0U ? static_cast<std::int16_t>(pic.height) : 1080;
            s->sendMouseMoveAbs(static_cast<std::int16_t>(std::lround(cx * rw)),
                                static_cast<std::int16_t>(std::lround(cy * rh)), rw, rh);
            if (wheelV != 0) {
                s->sendMouseScroll(static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)));
            }
            if (wheelH != 0) {
                s->sendMouseHScroll(static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)));
            }
        }
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            std::uint8_t flags = proto::kPointerAbsFlagMove | proto::kPointerAbsFlagButtons;
            if (wheelV != 0 || wheelH != 0) { flags |= proto::kPointerAbsFlagScroll; }
            conn->client()->sendPointerAbs(
                static_cast<std::uint16_t>(std::lround(cx * 65535.0)),
                static_cast<std::uint16_t>(std::lround(cy * 65535.0)), buttons, flags,
                static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)), ++playInputSeq_,
                static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

void ScreenSessionManager::sendPlayPointerRel(int dx, int dy, std::uint8_t buttons, int wheelV,
                                              int wheelH, bool includeButtons) {
    if (includeButtons) { playPointerButtons_ = buttons; }
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) {
            if (dx != 0 || dy != 0) {
                s->sendMouseMoveRel(static_cast<std::int16_t>(std::clamp(dx, -32767, 32767)),
                                    static_cast<std::int16_t>(std::clamp(dy, -32767, 32767)));
            }
            if (wheelV != 0) {
                s->sendMouseScroll(static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)));
            }
            if (wheelH != 0) {
                s->sendMouseHScroll(static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)));
            }
        }
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            const auto flags = static_cast<std::uint8_t>(
                (playInputMode_ == QLatin1String("game") ? proto::kPointerRelFlagRawGameDelta
                                                         : 0U) |
                (includeButtons ? proto::kPointerRelFlagButtons : 0U));
            const std::uint8_t wireButtons = includeButtons ? buttons : playPointerButtons_;
            conn->client()->sendPointerRel(
                static_cast<std::int16_t>(std::clamp(dx, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(dy, -32767, 32767)), wireButtons, flags,
                static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)),
                static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

void ScreenSessionManager::sendPlayMouseButton(std::uint8_t buttonMask, bool pressed,
                                               int moonlightBtn) {
    playPointerButtons_ = buttonMask;
    if (isMoonlightPlayOpen() && moonlight_ != nullptr && moonlightBtn > 0) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) {
            s->sendMouseButton(pressed, static_cast<std::uint8_t>(moonlightBtn));
        }
        return;
    }
    sendPlayPointerRel(0, 0, buttonMask, 0, 0);
}

void ScreenSessionManager::sendPlaySpecialKey(const QString& chordId) {
    const auto* chord = dish::input::findSpecialKeyChord(chordId.toStdString());
    if (chord == nullptr) { return; }
    const auto nowUs = static_cast<std::uint32_t>(steadyNowMs() * 1000LL);
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) {
            const std::uint8_t mMods = dish::input::hidModifiersToMoonlight(chord->hidModifiers);
            s->sendKeyboard(true, chord->winVk, mMods);
            s->sendKeyboard(false, chord->winVk, 0U);
        }
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendKeyboard(chord->hidUsage, proto::kKeyFlagDown, chord->hidModifiers,
                                         ++playInputSeq_, nowUs);
            conn->client()->sendKeyboard(chord->hidUsage, 0U, 0U, ++playInputSeq_, nowUs + 4000U);
        }
    }
}

void ScreenSessionManager::sendPlayGuideButton(const QString& connectionId) {
    // Sends a clean Guide / Home button pulse on slot 0 (Select+Y, Play overlay,
    // or Cast Companion Remote while casting without a local stream).
    if (connectionId.isEmpty() && isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_)) {
            s->sendControllerState(0, 0x0400U, 0, 0, 0, 0, 0, 0);
            s->sendControllerState(0, 0x0000U, 0, 0, 0, 0, 0, 0);
        }
        return;
    }
    const QString targetConnId =
        !connectionId.isEmpty()
            ? connectionId
            : (activeStream_ != nullptr ? activeStream_->connectionId : QString());
    if (!targetConnId.isEmpty() && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(targetConnId); conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendReport(0, 0x0400U, 0, 0, 0, 0, 0, 0, 0);
            conn->client()->sendReport(0, 0x0000U, 0, 0, 0, 0, 0, 0, 0);
        }
    }
}

void ScreenSessionManager::releaseAllPlayKeys() {
    if (isMoonlightPlayOpen() && moonlight_ != nullptr) {
        if (auto* s = moonlight_->session(activeMoonlightHostUuid_); s != nullptr) {
            for (const std::uint16_t vk : heldMoonlightKeys_) { s->sendKeyboard(false, vk, 0U); }
        }
        heldMoonlightKeys_.clear();
        return;
    }
    if (activeStream_ != nullptr && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(activeStream_->connectionId);
            conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendKeyboard(0U, proto::kKeyFlagReleaseAll, 0U, ++playInputSeq_,
                                         static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

// ── D-104 Rich App Library & Thread-Safe Offline Artwork Cache ───────────────
void ScreenSessionManager::refreshAppLibrary(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        moonlight_->refreshApps(connectionId);
        return;
    }
    if (wifi_ == nullptr) { return; }
    PcRecord& rec = records_[connectionId];
    rec.libraryScanning = true;
    Q_EMIT stateChanged();
    wifi_->fetchScreenLibrary(connectionId, uiAcceptLanguage(), rec.libraryEtag,
                              [this, connectionId](const models::ScreenLibraryResponse& resp) {
                                  PcRecord& entry = records_[connectionId];
                                  entry.libraryScanning = false;
                                  if (!resp.ok() || resp.notModified) {
                                      Q_EMIT stateChanged();
                                      return;
                                  }
                                  entry.libraryApps = resp.apps;
                                  entry.offlineLibraryLoaded = true;
                                  entry.libraryEtag = resp.etag;
                                  saveOfflineLibraryCache(connectionId, resp.apps);
                                  int queued = 0;
                                  for (const auto& app : resp.apps) {
                                      if (queued >= kMaxEagerArtPrefetch) { break; }
                                      if (app.art.cover.available || app.hasArt) {
                                          requestAppArt(connectionId, app.id,
                                                        QStringLiteral("cover"));
                                          ++queued;
                                      }
                                  }
                                  Q_EMIT stateChanged();
                              });
}

bool ScreenSessionManager::isAppLibraryScanning(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    const auto it = records_.constFind(connectionId);
    return it != records_.constEnd() && it->libraryScanning;
}

QVariantList ScreenSessionManager::allAppsFor(const QString& connectionId) const {
    QVariantList out;
    if (connectionId.isEmpty()) { return out; }
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        struct MlSortEntry {
            moon::MoonlightApp app;
            dish::screen::LibraryItemKey key;
        };
        std::vector<MlSortEntry> items;
        const auto rawApps = moonlight_->apps(connectionId);
        items.reserve(static_cast<std::size_t>(rawApps.size()));
        for (const auto& app : rawApps) {
            const bool isDesk =
                app.title.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
            dish::screen::LibraryItemKey k;
            k.id = app.id.toStdString();
            k.name = app.title.toStdString();
            k.kind = isDesk ? "desktop" : "game";
            k.category = isDesk ? "desktop" : "game";
            k.source = "moonlight";
            k.running = isMoonlightPlayOpen() && activeMoonlightHostUuid_ == connectionId &&
                        activeMoonlightAppId_ == app.id;
            k.hasCustomSettings = hasGameStreamOverride(connectionId, app.id);
            items.push_back(MlSortEntry{app, std::move(k)});
        }
        std::sort(items.begin(), items.end(), [](const MlSortEntry& a, const MlSortEntry& b) {
            const bool aLaunch = dish::screen::isWidescreenLauncherItem(a.key);
            const bool bLaunch = dish::screen::isWidescreenLauncherItem(b.key);
            if (aLaunch != bLaunch) { return aLaunch && !bLaunch; }
            return aLaunch ? dish::screen::compareLauncherItems(a.key, b.key)
                           : dish::screen::compareLibraryItems(a.key, b.key);
        });
        for (const auto& entry : items) {
            const auto& app = entry.app;
            const bool isDesk = entry.key.category == "desktop";
            const bool hasCover =
                artCache_ != nullptr &&
                artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("cover"));
            QVariantMap row;
            row.insert(QStringLiteral("appId"), app.id);
            row.insert(QStringLiteral("name"), app.title);
            row.insert(QStringLiteral("sortTitle"), app.title);
            row.insert(QStringLiteral("kind"), QString::fromStdString(entry.key.kind));
            row.insert(QStringLiteral("category"), QString::fromStdString(entry.key.category));
            row.insert(QStringLiteral("source"), QStringLiteral("moonlight"));
            row.insert(QStringLiteral("glyph"),
                       isDesk ? QStringLiteral("app-desktop") : QStringLiteral("app"));
            row.insert(QStringLiteral("installed"), true);
            row.insert(QStringLiteral("running"), entry.key.running);
            row.insert(QStringLiteral("closable"), false);
            row.insert(QStringLiteral("lastPlayed"), qint64(0));
            row.insert(QStringLiteral("playtimeMinutes"), 0);
            row.insert(QStringLiteral("sizeOnDiskBytes"), quint64(0));
            row.insert(QStringLiteral("releaseYear"), 0);
            row.insert(QStringLiteral("genres"), QStringList{});
            row.insert(QStringLiteral("favorite"), false);
            row.insert(QStringLiteral("hidden"), false);
            row.insert(QStringLiteral("hdrSupported"), app.hdrSupported);
            row.insert(QStringLiteral("hasCustomSettings"), entry.key.hasCustomSettings);
            row.insert(QStringLiteral("monogram"),
                       QString::fromStdString(dish::library::fallbackMonogram(entry.key.name)));
            row.insert(QStringLiteral("fallbackPaletteIdx"),
                       static_cast<int>(dish::library::fallbackPaletteIndex(entry.key.id)));
            row.insert(QStringLiteral("hasArt"), hasCover);
            row.insert(QStringLiteral("artAvailable"), true);
            row.insert(QStringLiteral("artAspect"),
                       artCache_ != nullptr
                           ? artCache_->aspectFor(connectionId, app.id, QStringLiteral("cover"))
                           : QString());
            row.insert(QStringLiteral("artUrl"),
                       artCache_ != nullptr
                           ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("cover"))
                           : QString());
            row.insert(QStringLiteral("hasHeroArt"), false);
            row.insert(QStringLiteral("heroArtUrl"), QString());
            row.insert(QStringLiteral("hasLogoArt"), false);
            row.insert(QStringLiteral("logoArtUrl"), QString());
            out.push_back(row);
        }
        return out;
    }
    auto& recRef = const_cast<ScreenSessionManager*>(this)->records_[connectionId];
    ensureOfflineLibraryLoaded(connectionId, recRef);
    const auto it = records_.constFind(connectionId);
    if (it == records_.constEnd()) { return out; }

    // Merge live running/closing/stillRunning status from GET /api/screen onto
    // the full library catalog so running dots and close states stay live.
    QHash<QString, const models::ScreenAppDto*> liveById;
    if (it->hasScreenState) {
        for (const auto& liveApp : it->lastState.apps) { liveById.insert(liveApp.id, &liveApp); }
    }
    const QList<models::ScreenAppDto>& sourceList =
        !it->libraryApps.isEmpty() ? it->libraryApps
                                   : (it->hasScreenState ? it->lastState.apps : it->rememberedApps);
    struct SatSortEntry {
        models::ScreenAppDto app;
        QString locName;
        dish::screen::LibraryItemKey key;
    };
    std::vector<SatSortEntry> items;
    items.reserve(static_cast<std::size_t>(sourceList.size()));
    for (models::ScreenAppDto app : sourceList) {
        if (app.hidden) { continue; }
        if (const auto liveIt = liveById.constFind(app.id); liveIt != liveById.constEnd()) {
            app.running = liveIt.value()->running;
            app.closing = liveIt.value()->closing;
            app.stillRunning = liveIt.value()->stillRunning;
            app.closeState = liveIt.value()->closeState;
        }
        if (it->closingAppId.has_value() && *it->closingAppId == app.id) { app.closing = true; }
        if (it->stillRunningAppId.has_value() && *it->stillRunningAppId == app.id) {
            app.stillRunning = true;
        }
        QString locName = localizedAppName(app);
        const bool hasCustom = hasGameStreamOverride(connectionId, app.id);
        dish::screen::LibraryItemKey key = libraryKeyForSatellite(app, locName, hasCustom);
        items.push_back(SatSortEntry{std::move(app), std::move(locName), std::move(key)});
    }
    std::sort(items.begin(), items.end(), [](const SatSortEntry& a, const SatSortEntry& b) {
        const bool aLaunch = dish::screen::isWidescreenLauncherItem(a.key);
        const bool bLaunch = dish::screen::isWidescreenLauncherItem(b.key);
        if (aLaunch != bLaunch) { return aLaunch && !bLaunch; }
        return aLaunch ? dish::screen::compareLauncherItems(a.key, b.key)
                       : dish::screen::compareLibraryItems(a.key, b.key);
    });
    for (const auto& entry : items) {
        const auto& app = entry.app;
        const bool desk = isDesktopApp(app);
        const bool coverAvail = app.art.cover.available || app.hasArt;
        const bool heroAvail = app.art.hero.available;
        const bool logoAvail = app.art.logo.available;
        const bool coverCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("cover"));
        const bool heroCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("hero"));
        const bool logoCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("logo"));
        QVariantMap row;
        row.insert(QStringLiteral("appId"), app.id);
        row.insert(QStringLiteral("name"), entry.locName);
        row.insert(QStringLiteral("sortTitle"),
                   app.sortTitle.isEmpty() ? entry.locName : app.sortTitle);
        row.insert(QStringLiteral("kind"), app.kind);
        row.insert(QStringLiteral("category"),
                   app.category.isEmpty()
                       ? (desk ? QStringLiteral("desktop") : QStringLiteral("game"))
                       : app.category);
        row.insert(QStringLiteral("source"), app.source);
        row.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
        row.insert(QStringLiteral("installed"), app.installed);
        row.insert(QStringLiteral("running"), !desk && app.running);
        row.insert(QStringLiteral("closing"), app.closing);
        row.insert(QStringLiteral("stillRunning"), app.stillRunning);
        row.insert(QStringLiteral("closable"), app.closable && !desk);
        row.insert(QStringLiteral("lastPlayed"), static_cast<qint64>(app.lastPlayed));
        row.insert(QStringLiteral("playtimeMinutes"), app.playtimeMinutes);
        row.insert(QStringLiteral("sizeOnDiskBytes"), static_cast<quint64>(app.sizeOnDiskBytes));
        row.insert(QStringLiteral("releaseYear"), app.releaseYear);
        row.insert(QStringLiteral("genres"), app.genres);
        row.insert(QStringLiteral("favorite"), app.favorite);
        row.insert(QStringLiteral("hidden"), app.hidden);
        row.insert(QStringLiteral("hdrSupported"), app.hdrSupported);
        row.insert(QStringLiteral("hasCustomSettings"), entry.key.hasCustomSettings);
        const QString cachedAspect =
            artCache_ != nullptr
                ? artCache_->aspectFor(connectionId, app.id, QStringLiteral("cover"))
                : QString();
        row.insert(QStringLiteral("monogram"),
                   QString::fromStdString(dish::library::fallbackMonogram(entry.key.name)));
        row.insert(QStringLiteral("fallbackPaletteIdx"),
                   static_cast<int>(dish::library::fallbackPaletteIndex(entry.key.id)));
        row.insert(QStringLiteral("hasArt"), coverCached);
        row.insert(QStringLiteral("artAvailable"), coverAvail);
        row.insert(QStringLiteral("artAspect"),
                   !cachedAspect.isEmpty() ? cachedAspect : app.art.cover.aspect);
        row.insert(QStringLiteral("artUrl"),
                   (coverAvail || coverCached) && artCache_ != nullptr
                       ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("cover"))
                       : QString());
        row.insert(QStringLiteral("hasHeroArt"), heroCached);
        row.insert(QStringLiteral("heroArtAvailable"), heroAvail);
        row.insert(QStringLiteral("heroArtUrl"),
                   (heroAvail || heroCached) && artCache_ != nullptr
                       ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("hero"))
                       : QString());
        row.insert(QStringLiteral("hasLogoArt"), logoCached);
        row.insert(QStringLiteral("logoArtAvailable"), logoAvail);
        row.insert(QStringLiteral("logoArtUrl"),
                   (logoAvail || logoCached) && artCache_ != nullptr
                       ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("logo"))
                       : QString());
        out.push_back(row);
    }
    return out;
}

QByteArray ScreenSessionManager::cachedAppArt(const QString& connectionId, const QString& appId,
                                              const QString& variant) const {
    return artCache_ != nullptr ? artCache_->rawBytes(connectionId, appId, variant) : QByteArray{};
}

void ScreenSessionManager::requestAppArt(const QString& connectionId, const QString& appId,
                                         const QString& variant) {
    if (connectionId.isEmpty() || appId.isEmpty() || artCache_ == nullptr) { return; }
    const QString normVariant = AppArtCache::normalizeVariant(variant);
    const QString flightKey =
        connectionId + QLatin1Char('\x1f') + appId + QLatin1Char('\x1f') + normVariant;
    if (artInFlight_.contains(flightKey)) { return; }

    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        if (normVariant != QLatin1String("cover")) { return; }
        if (artCache_->hasCachedArt(connectionId, appId, normVariant)) { return; }
        artInFlight_.insert(flightKey);
        moonlight_->fetchAppAsset(
            connectionId, appId,
            [this, flightKey, connectionId, appId, normVariant](int status, const QByteArray& b) {
                artInFlight_.remove(flightKey);
                if (status == 200 && !b.isEmpty() &&
                    artCache_->put(connectionId, appId, normVariant, b)) {
                    queueArtReadyNotification(connectionId, appId);
                }
            });
        return;
    }

    if (wifi_ != nullptr) {
        const QString cachedEtag = artCache_->etagFor(connectionId, appId, normVariant);
        if (artCache_->hasCachedArt(connectionId, appId, normVariant) && !cachedEtag.isEmpty()) {
            // Check whether library metadata advertises the exact same ETag.
            if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
                for (const auto& app : recIt->libraryApps) {
                    if (app.id != appId) { continue; }
                    const QString advertisedEtag =
                        normVariant == QLatin1String("hero")   ? app.art.hero.etag
                        : normVariant == QLatin1String("logo") ? app.art.logo.etag
                        : normVariant == QLatin1String("icon")
                            ? app.art.icon.etag
                            : (!app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag);
                    if (!advertisedEtag.isEmpty() && advertisedEtag == cachedEtag) { return; }
                    break;
                }
            }
        }
        artInFlight_.insert(flightKey);
        wifi_->fetchScreenAppArtWithMeta(
            connectionId, appId, normVariant, cachedEtag,
            [this, flightKey, connectionId, appId,
             normVariant](int status, const QByteArray& b, const QString& respEtag, const QString&,
                          const QString& respAspect) {
                artInFlight_.remove(flightKey);
                if (status == 200 && !b.isEmpty() &&
                    artCache_->put(connectionId, appId, normVariant, b, respEtag, respAspect)) {
                    queueArtReadyNotification(connectionId, appId);
                }
            });
    }
}

void ScreenSessionManager::queueArtReadyNotification(const QString& connectionId,
                                                     const QString& appId) {
    pendingArtReady_[connectionId].insert(appId);
    if (!artNotifyTimer_.isActive()) { artNotifyTimer_.start(); }
}

void ScreenSessionManager::flushPendingArtReady() {
    const auto batch = std::move(pendingArtReady_);
    pendingArtReady_.clear();
    for (auto it = batch.constBegin(); it != batch.constEnd(); ++it) {
        QStringList ids;
        ids.reserve(it.value().size());
        for (const QString& id : it.value()) { ids.append(id); }
        Q_EMIT appArtReady(it.key(), ids);
    }
}

QString ScreenSessionManager::offlineLibraryPathFor(const QString& connectionId) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    const QString root = !base.isEmpty()
                             ? (base + QStringLiteral("/com.tinkernorth.Dish/library"))
                             : (QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                                QStringLiteral("/library"));
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(connectionId.toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(32));
    return root + QLatin1Char('/') + hash + QStringLiteral(".json");
}

void ScreenSessionManager::ensureOfflineLibraryLoaded(const QString& connectionId,
                                                      PcRecord& rec) const {
    if (rec.offlineLibraryLoaded || !rec.libraryApps.isEmpty()) { return; }
    rec.offlineLibraryLoaded = true;
    QFile f(offlineLibraryPathFor(connectionId));
    if (!f.open(QIODevice::ReadOnly)) { return; }
    const QByteArray raw = f.read(qint64{8} * 1024 * 1024);
    f.close();
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) { return; }
    for (const auto& entry : doc.array()) {
        if (entry.isObject()) {
            rec.libraryApps.append(models::ScreenAppDto::fromJson(entry.toObject()));
        }
    }
}

void ScreenSessionManager::saveOfflineLibraryCache(const QString& connectionId,
                                                   const QList<models::ScreenAppDto>& apps) const {
    const QString path = offlineLibraryPathFor(connectionId);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonArray arr;
    for (const auto& app : apps) { arr.append(app.toJson()); }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) { return; }
    const QByteArray bytes = QJsonDocument(arr).toJson(QJsonDocument::Compact);
    if (out.write(bytes) == bytes.size()) { out.commit(); }
}

void ScreenSessionManager::purgeOfflineLibraryCache(const QString& connectionId) const {
    QFile::remove(offlineLibraryPathFor(connectionId));
}

QVariantList ScreenSessionManager::activeCastSessions() const {
    QVariantList out;
    if (wifi_ == nullptr) { return out; }
    for (const auto& pc : collectKnownPcs(wifi_)) {
        const auto it = records_.constFind(pc.id);
        if (it == records_.constEnd() || !it->hasScreenState) { continue; }
        if (it->lastState.video.on != QLatin1String("cast")) { continue; }
        QVariantMap row;
        row.insert(QStringLiteral("connectionId"), pc.id);
        row.insert(QStringLiteral("pcName"), pc.name);
        row.insert(QStringLiteral("tvName"), it->lastState.video.name);
        row.insert(QStringLiteral("targetId"), it->lastState.video.target);
        row.insert(QStringLiteral("sentBySelf"),
                   it->lastState.video.sentBy == QLatin1String("self"));
        QString appName;
        if (it->lastState.app.has_value()) {
            const QString aid = it->lastState.app->id;
            for (const auto& a : it->lastState.apps) {
                if (a.id == aid) {
                    appName = localizedAppName(a);
                    break;
                }
            }
            if (appName.isEmpty() && aid == QLatin1String("desktop")) { appName = tr("Desktop"); }
        }
        row.insert(QStringLiteral("appName"), appName);
        row.insert(QStringLiteral("overlayMode"), castOverlayModeFor(pc.id));
        const auto snap = buildSnapshot(pc.id);
        row.insert(QStringLiteral("soundHereOn"),
                   snap.audioRoute == dish::screen::AudioRoute::Device &&
                       dish::screen::effectiveAudioOn(snap) == dish::screen::PlaceOn::Self);
        out.push_back(row);
    }
    return out;
}

bool ScreenSessionManager::supportsMultiStream(const QString& connectionId) const {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return false; }
    const auto* conn = wifi_->get(connectionId);
    return conn != nullptr && proto::settledSpeaksV8(conn->settledProtocolVersion());
}

void ScreenSessionManager::refreshMultiStreamState(const QString& connectionId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    // Live Satellite embeds multiStream summary inside GET /api/screen and serves
    // detailed virtualDisplayDriver/display status at GET /api/screen/displays.
    fetchScreenState(connectionId);
    wifi_->fetchScreenDisplays(connectionId,
                               [this, connectionId](const models::ScreenDisplaysResponseDto& resp) {
                                   if (!resp.ok()) { return; }
                                   PcRecord& rec = records_[connectionId];
                                   rec.displays = resp.displays;
                                   rec.virtualDisplayAvailable = resp.virtualDisplayAvailable;
                                   rec.maxVirtualDisplays = resp.maxVirtualDisplays;
                                   rec.activeVirtualDisplays = resp.activeVirtualDisplays;
                                   Q_EMIT stateChanged();
                               });
}

QVariantMap ScreenSessionManager::multiStreamStateFor(const QString& connectionId) const {
    QVariantMap out;
    const bool supported = supportsMultiStream(connectionId);
    out.insert(QStringLiteral("supported"), supported);
    const auto it = records_.constFind(connectionId);
    if (!supported || it == records_.constEnd()) {
        out.insert(QStringLiteral("streams"), QVariantList{});
        out.insert(QStringLiteral("displays"), QVariantList{});
        out.insert(QStringLiteral("roster"), QVariantList{});
        out.insert(QStringLiteral("isAdmin"), false);
        out.insert(QStringLiteral("panicMuted"), false);
        out.insert(QStringLiteral("panicMutedGuests"), false);
        out.insert(QStringLiteral("panicMuteGuests"), false);
        out.insert(QStringLiteral("virtualDisplayAvailable"), false);
        out.insert(QStringLiteral("hasOtherViewer"), false);
        out.insert(QStringLiteral("activeStreamId"), QString());
        return out;
    }

    auto labelForDisplay = [&it](const QString& displayId, const QString& kind) -> QString {
        for (const auto& d : it->displays) {
            if (d.id == displayId && !d.label.isEmpty()) { return d.label; }
        }
        return kind == QLatin1String("virtual") ? tr("Virtual screen") : tr("Primary screen");
    };

    bool hasOtherViewer = it->hasScreenState && it->lastState.video.on == QLatin1String("other");
    QString ownPolicy = QStringLiteral("interactive");

    QVariantList streamsList;
    for (const auto& st : it->multiStreams) {
        const bool isOwn = st.isOwnStream || (!it->activeMultiStreamId.isEmpty() &&
                                              st.streamId == it->activeMultiStreamId);
        if (!isOwn) { hasOtherViewer = true; }
        if (isOwn && !st.inputPolicy.isEmpty()) { ownPolicy = st.inputPolicy; }

        QVariantList streamViewers;
        if (!st.viewers.isEmpty()) {
            for (const auto& v : st.viewers) {
                QVariantMap vm;
                vm.insert(QStringLiteral("deviceId"), v.deviceId);
                vm.insert(QStringLiteral("deviceName"), v.deviceName);
                vm.insert(QStringLiteral("role"), v.role);
                vm.insert(QStringLiteral("inputPolicy"), v.inputPolicy);
                vm.insert(QStringLiteral("isSelf"), v.isSelf);
                vm.insert(QStringLiteral("isOwner"), v.isOwner);
                vm.insert(QStringLiteral("streamId"),
                          v.streamId.isEmpty() ? st.streamId : v.streamId);
                vm.insert(QStringLiteral("displayId"),
                          v.displayId.isEmpty() ? st.displayId : v.displayId);
                streamViewers.push_back(vm);
            }
        } else {
            // Live Satellite v8 represents each viewer as a StreamEntry in multiStream.streams[].
            QVariantMap vm;
            vm.insert(QStringLiteral("deviceId"), st.ownerDeviceId);
            vm.insert(QStringLiteral("deviceName"),
                      !st.ownerDeviceName.isEmpty()
                          ? st.ownerDeviceName
                          : (isOwn ? tr("This device") : tr("Another device")));
            vm.insert(QStringLiteral("role"), st.ownerRole);
            vm.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
            vm.insert(QStringLiteral("isSelf"), isOwn);
            vm.insert(QStringLiteral("isOwner"), true);
            vm.insert(QStringLiteral("streamId"), st.streamId);
            vm.insert(QStringLiteral("displayId"), st.displayId);
            streamViewers.push_back(vm);
        }

        QVariantMap m;
        m.insert(QStringLiteral("streamId"), st.streamId);
        m.insert(QStringLiteral("displayId"), st.displayId);
        m.insert(QStringLiteral("displayKind"), st.displayKind);
        m.insert(QStringLiteral("displayLabel"), labelForDisplay(st.displayId, st.displayKind));
        m.insert(QStringLiteral("appId"), st.appId);
        m.insert(QStringLiteral("appName"), st.appName);
        m.insert(QStringLiteral("ownerDeviceId"), st.ownerDeviceId);
        m.insert(QStringLiteral("ownerDeviceName"), st.ownerDeviceName);
        m.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
        m.insert(QStringLiteral("audioRoute"), st.audioRoute);
        m.insert(QStringLiteral("viewerCount"),
                 std::max(st.viewerCount, static_cast<int>(streamViewers.size())));
        m.insert(QStringLiteral("viewers"), streamViewers);
        m.insert(QStringLiteral("isOwnStream"), isOwn);
        m.insert(QStringLiteral("canJoin"), st.canJoin);
        m.insert(QStringLiteral("canTakeOver"), st.canTakeOver || it->isAdmin);
        streamsList.push_back(m);
    }
    QVariantList displaysList;
    for (const auto& d : it->displays) {
        QVariantMap dm;
        dm.insert(QStringLiteral("id"), d.id);
        dm.insert(QStringLiteral("label"), d.label);
        dm.insert(QStringLiteral("kind"), d.kind);
        dm.insert(QStringLiteral("width"), d.width);
        dm.insert(QStringLiteral("height"), d.height);
        dm.insert(QStringLiteral("refreshHz"), d.refreshHz);
        dm.insert(QStringLiteral("hdr10"), d.hdr10);
        dm.insert(QStringLiteral("primary"), d.primary);
        dm.insert(QStringLiteral("attachCount"), d.attachCount);
        dm.insert(QStringLiteral("inUse"), d.inUse);
        displaysList.push_back(dm);
    }
    QVariantList rosterList;
    for (const auto& r : it->roster) {
        if (r.isSelf) { ownPolicy = r.inputPolicy; }
        QVariantMap rm;
        rm.insert(QStringLiteral("deviceId"), r.deviceId);
        rm.insert(QStringLiteral("deviceName"), r.deviceName);
        rm.insert(QStringLiteral("role"), r.role);
        rm.insert(QStringLiteral("inputPolicy"), r.inputPolicy);
        rm.insert(QStringLiteral("isSelf"), r.isSelf);
        rm.insert(QStringLiteral("isOwner"), r.isOwner);
        rm.insert(QStringLiteral("streamId"), r.streamId);
        rm.insert(QStringLiteral("displayId"), r.displayId);
        rm.insert(QStringLiteral("platform"), r.platform);
        rosterList.push_back(rm);
    }

    out.insert(QStringLiteral("streams"), streamsList);
    out.insert(QStringLiteral("displays"), displaysList);
    out.insert(QStringLiteral("roster"), rosterList);
    out.insert(QStringLiteral("isAdmin"), it->isAdmin);
    out.insert(QStringLiteral("panicMuted"), it->panicMuteGuests);
    out.insert(QStringLiteral("panicMutedGuests"), it->panicMuteGuests);
    out.insert(QStringLiteral("panicMuteGuests"), it->panicMuteGuests);
    out.insert(QStringLiteral("virtualDisplayAvailable"), it->virtualDisplayAvailable);
    out.insert(QStringLiteral("maxVirtualDisplays"), it->maxVirtualDisplays);
    out.insert(QStringLiteral("activeVirtualDisplays"), it->activeVirtualDisplays);
    out.insert(QStringLiteral("hasOtherViewer"), hasOtherViewer);
    out.insert(QStringLiteral("activeStreamId"), it->activeMultiStreamId);
    out.insert(QStringLiteral("ownInputPolicy"), ownPolicy);
    return out;
}

void ScreenSessionManager::applyMultiStreamResponse(const QString& connectionId,
                                                    const models::MultiStreamResponseDto& resp) {
    if (!resp.ok()) {
        if (notifications_ != nullptr) {
            models::DishNotification n;
            n.kind = QStringLiteral("screen.multiStreamError");
            n.severity = models::DishNotification::Severity::Warn;
            const QString code = resp.code.value_or(resp.error.value_or(QString()));
            if (code == QLatin1String(proto::kErrCodeTakeoverRequiresAdmin)) {
                n.message = tr("Only an admin device can take over another viewer’s screen.");
            } else if (code == QLatin1String(proto::kErrCodeVirtualDisplayLimitReached)) {
                n.message = tr("All virtual displays on this PC are in use.");
            } else if (code == QLatin1String(proto::kErrCodeVirtualDisplayDriverUnavailable)) {
                n.message = tr("Virtual display driver is not available on this PC.");
            } else if (code == QLatin1String(proto::kErrCodeEncoderCapacityExhausted)) {
                n.message = tr("The PC’s video encoder is at capacity.");
            } else {
                n.message = tr("Couldn’t start the screen session.");
            }
            notifications_->post(std::move(n));
        }
        return;
    }
    PcRecord& rec = records_[connectionId];
    if (resp.stream.has_value()) {
        const auto& st = *resp.stream;
        rec.activeMultiStreamId = st.streamId;
        if (st.media.has_value()) { startStream(connectionId, *st.media); }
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

void ScreenSessionManager::joinExistingStream(const QString& connectionId,
                                              const QString& streamId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
    const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
    const int port = boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
    QString targetDisplayId;
    if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
        for (const auto& st : recIt->multiStreams) {
            if (st.streamId == streamId && !st.displayId.isEmpty()) {
                targetDisplayId = st.displayId;
                break;
            }
        }
        if (targetDisplayId.isEmpty()) {
            for (const auto& d : recIt->displays) {
                if (d.primary && !d.id.isEmpty()) {
                    targetDisplayId = d.id;
                    break;
                }
            }
        }
    }
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = std::move(targetDisplayId);
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = buildViewerOffer(connectionId, port);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void ScreenSessionManager::createVirtualStream(const QString& connectionId, const QString& appId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        playApp(connectionId, appId.isEmpty() ? QStringLiteral("desktop") : appId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
    const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
    const int port = boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
    const auto resolved = resolvedStreamSettingsFor(connectionId, appId, /*includeLive=*/false);
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("create_virtual");
    req.virtualWidth = resolved.resolvedWidth;
    req.virtualHeight = resolved.resolvedHeight;
    req.virtualRefreshHz = resolved.resolvedFps;
    req.virtualHdr10 = resolved.resolvedHdr10;
    req.app = appId;
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = buildViewerOffer(connectionId, port);
    if (!resolved.effective.isDefaultAuto()) {
        req.quickSettings =
            serializeQuickSettingsJson(resolved, resolved.display.chroma444Supported);
    }
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void ScreenSessionManager::takeOverStream(const QString& connectionId, const QString& streamId,
                                          const QString& appId) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) {
        showScreenHere(connectionId);
        return;
    }
    releaseOtherActiveStream(connectionId);
    if (mediaSockFd_ < 0) { mediaSockFd_ = openMediaSocket(); }
    const std::uint16_t boundPort = mediaSocketPort(mediaSockFd_);
    const int port = boundPort != 0U ? static_cast<int>(boundPort) : proto::kDefaultScreenPort;
    QString targetDisplayId;
    if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
        for (const auto& st : recIt->multiStreams) {
            if (st.streamId == streamId && !st.displayId.isEmpty()) {
                targetDisplayId = st.displayId;
                break;
            }
        }
    }
    models::MultiStreamCreateRequest req;
    req.displayMode = QStringLiteral("attach");
    req.displayId = std::move(targetDisplayId);
    req.app = appId;
    req.takeOver = true;
    req.audioRoute = QStringLiteral("with_stream");
    req.viewer = buildViewerOffer(connectionId, port);
    wifi_->createScreenStream(connectionId, req, uiAcceptLanguage(),
                              [this, connectionId](const models::MultiStreamResponseDto& resp) {
                                  applyMultiStreamResponse(connectionId, resp);
                              });
}

void ScreenSessionManager::leaveMultiStream(const QString& connectionId, bool stopApp) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    PcRecord& rec = records_[connectionId];
    const QString sid = rec.activeMultiStreamId;
    rec.activeMultiStreamId.clear();
    stopActiveStream(true);
    if (!sid.isEmpty() && supportsMultiStream(connectionId)) {
        wifi_->deleteScreenStream(connectionId, sid, stopApp,
                                  [this, connectionId](int, bool, const QString&) {
                                      refreshMultiStreamState(connectionId);
                                  });
    }
    Q_EMIT stateChanged();
}

void ScreenSessionManager::setStreamInputPolicy(const QString& connectionId,
                                                const QString& streamId,
                                                const QString& targetDeviceId,
                                                const QString& policy) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    wifi_->setStreamInputPolicy(
        connectionId, streamId, targetDeviceId, policy,
        [this, connectionId](int, bool, const QString&) { refreshMultiStreamState(connectionId); });
}

void ScreenSessionManager::setRosterPanicMute(const QString& connectionId, bool muted) {
    if (!supportsMultiStream(connectionId) || wifi_ == nullptr) { return; }
    records_[connectionId].panicMuteGuests = muted;
    Q_EMIT stateChanged();
    wifi_->setRosterPanicMute(connectionId, muted, [this, connectionId](int, bool, const QString&) {
        refreshMultiStreamState(connectionId);
    });
}

void ScreenSessionManager::setCastOverlay(const QString& connectionId, const QString& mode) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return; }
    const auto wire = dish::screen::castOverlayWireToken(mode.toStdString());
    const QString norm = QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size()));
    records_[connectionId].castOverlayMode = norm;
    Q_EMIT stateChanged();
    wifi_->setCastOverlay(connectionId, models::CastOverlayRequest{norm},
                          [](int, bool, const QString&) {});
}

QString ScreenSessionManager::castOverlayModeFor(const QString& connectionId) const {
    const auto it = records_.constFind(connectionId);
    if (it != records_.constEnd() && !it->castOverlayMode.isEmpty()) { return it->castOverlayMode; }
    return QStringLiteral("intro");
}

void ScreenSessionManager::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                            const QString& appName) {
    if (moonlight_ == nullptr || hostUuid.isEmpty()) { return; }
    // Mutual exclusion: release any active Satellite picture or sound session
    // cleanly over REST before starting Moonlight Play.
    releaseOtherActiveStream(hostUuid);
    stopActiveStream(true);
    heldMoonlightKeys_.clear();
    liveSessionOverride_.reset();
    reconfigureStatus_.clear();
    reconfigureNotice_.clear();

    const auto resolved = resolvedStreamSettingsFor(hostUuid, appId, /*includeLive=*/false);
    const moonrtsp::StreamConfig cfg = buildMoonlightStreamConfig(resolved, videoCaps_);

    if (hooks_.bindUnboundPads) { (void)hooks_.bindUnboundPads(hostUuid); }
    if (resolved.effective.sessionMode == dish::screen::SessionModePreference::Desktop) {
        playInputMode_ = QStringLiteral("desktop");
        playInputModeUserOverride_ = true;
    } else if (resolved.effective.sessionMode == dish::screen::SessionModePreference::Game) {
        playInputMode_ = QStringLiteral("game");
        playInputModeUserOverride_ = true;
    } else {
        playInputMode_ = (appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0)
                             ? QStringLiteral("desktop")
                             : QStringLiteral("game");
        playInputModeUserOverride_ = false;
    }
    activeMoonlightHostUuid_ = hostUuid;
    activeMoonlightAppId_ = appId;
    activeMoonlightAppName_ = appName;
    moonlight_->startPlayApp(hostUuid, appId, appName, cfg, &frameExchange_, videoCaps_, priority_);
    Q_EMIT stateChanged();
}

} // namespace dish::source::screen
