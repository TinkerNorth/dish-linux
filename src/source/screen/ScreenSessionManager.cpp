// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenSessionManager.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Util/Hex.h"
#include "core/model/Protocol.h"
#include "core/reducer/KeepAwake.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "source/notification/DishNotifications.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/system/ThreadPriority.h"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QHostAddress>
#include <QLocale>
#include <QMetaObject>
#include <QNetworkInterface>
#include <QScreen>
#include <QSet>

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

struct DisplayColorProbe {
    bool hdr10 = false;
    int maxLuminanceNits = 0;
};

// Probes the primary screen's bit depth / HDR readiness via public Qt 6 ABI.
// On Wayland/X11 sessions exposing a 10-bit (30+ bpp) display pipeline, reports
// hdr10 = true so Satellite can negotiate native 10-bit PQ BT.2020 when the
// decoder also supports HEVC Main10.
DisplayColorProbe probePrimaryDisplayColor() noexcept {
    DisplayColorProbe out;
    const QScreen* screen = QGuiApplication::primaryScreen();
    if (screen == nullptr) { return out; }
    if (screen->depth() >= 30) {
        out.hdr10 = true;
        out.maxLuminanceNits = 1000;
    }
    return out;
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
                                           QObject* parent)
    : QObject(parent), wifi_(wifi), notifications_(notifications), priority_(priority),
      hooks_(std::move(hooks)), videoCaps_(probeVideoCapabilities()),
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

    housekeepingTimer_.setInterval(kHousekeepingIdleIntervalMs);
    QObject::connect(&housekeepingTimer_, &QTimer::timeout, this,
                     &ScreenSessionManager::onHousekeepingTick);
    housekeepingTimer_.start();

    statsTimer_.setInterval(kStatsIntervalMs);
    QObject::connect(&statsTimer_, &QTimer::timeout, this, &ScreenSessionManager::onStatsTick);
    statsTimer_.start();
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

bool ScreenSessionManager::playSurfaceOpen() const noexcept {
    return activeStream_ != nullptr && activeStream_->hasVideo;
}

QString ScreenSessionManager::playSurfaceConnectionId() const {
    return playSurfaceOpen() ? activeStream_->connectionId : QString();
}

QString ScreenSessionManager::playSurfaceTitle() const {
    if (!playSurfaceOpen()) { return {}; }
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

    const QString connId = activeStream_->connectionId;
    const auto snap = buildSnapshot(connId);
    const PictureStats pic = frameExchange_.stats();

    dish::screen::TelemetryHudInput in;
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
        in.bitsPerSecond = activeStream_->counters->bitsPerSecond.load(std::memory_order_relaxed);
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
    } else if (audioOn == dish::screen::PlaceOn::Self &&
               snap.audioRoute != dish::screen::AudioRoute::Off) {
        in.audio = dish::screen::TelemetryAudioState::On;
    } else if (snap.audioRoute == dish::screen::AudioRoute::Off) {
        in.audio = dish::screen::TelemetryAudioState::Off;
    } else {
        in.audio = dish::screen::TelemetryAudioState::Elsewhere;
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
    out.insert(QStringLiteral("mutedLocally"), mutedLocally);
    out.insert(QStringLiteral("soundAction"), soundActionStr);
    out.insert(QStringLiteral("pillSoundAction"), soundActionStr);
    const bool hdrActiveNow =
        (activeStream_->videoHdr10) ||
        (activeStream_->counters != nullptr &&
         activeStream_->counters->hdr10Active.load(std::memory_order_relaxed));
    out.insert(QStringLiteral("pictureFigures"), playSurfaceStats());
    out.insert(QStringLiteral("codec"), activeStream_->videoCodec);
    out.insert(QStringLiteral("captureStrategy"), activeStream_->captureStrategy);
    out.insert(QStringLiteral("telemetryLine1"), hud.value(QStringLiteral("telemetryLine1")));
    out.insert(QStringLiteral("telemetryLine2"), hud.value(QStringLiteral("telemetryLine2")));
    out.insert(QStringLiteral("telemetryLine3"), hud.value(QStringLiteral("telemetryLine3")));
    out.insert(QStringLiteral("telemetryLine4"), hud.value(QStringLiteral("telemetryLine4")));
    out.insert(QStringLiteral("showCloseApp"), !appId.isEmpty() && !isDesktop);
    out.insert(QStringLiteral("hdrActive"), hdrActiveNow);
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

void ScreenSessionManager::onFrameEventReadable() {
    drainWakeFd(frameNotifyFd_);
    const bool hasFrames = frameExchange_.frameCount() > 0ULL;
    const bool firstFrame = !hadFirstFrame_ && hasFrames;
    if (firstFrame) { hadFirstFrame_ = true; }
    if (hasFrames) { lastFrameMs_ = steadyNowMs(); }
    updatePictureWakeHold();
    if (frameWakeCallback_) { frameWakeCallback_(); }
    if (firstFrame) { Q_EMIT stateChanged(); }
}

void ScreenSessionManager::onStatsTick() {
    if (activeStream_ != nullptr) { publishTelemetrySnapshot(); }
    if (!playSurfaceOpen()) { return; }
    if (activeStream_->counters != nullptr) {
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
            if (playSurfaceOpen() && activeStream_->connectionId == it.key()) {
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

    const QString prevAudioRoute = rec.hasScreenState ? rec.lastState.audio.route : QString();
    rec.lastState = state;
    rec.hasScreenState = true;
    rec.grantWithdrawn = false;
    rec.grantedThisRun = true;
    rec.lastRequestedEpoch = state.epoch;
    if (!state.apps.isEmpty()) { rec.rememberedApps = state.apps; }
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
        refreshTargets(connectionId);
    } else if (httpStatus == 422 && errCode == QLatin1String(proto::kErrNothingPlayable)) {
        if (soundOnlyAct) {
            if (playSurfaceOpen() && activeStream_->connectionId == connectionId) {
                rec.soundFailedUntilMs = steadyNowMs() + kTransientPillNoticeMs;
            } else {
                notifySoundEnding(dish::screen::SoundEndNotice::CouldNotPlay);
            }
        } else if (videoAct) {
            rec.localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
            rec.localEndingSinceMs = steadyNowMs();
        }
    } else if (soundOnlyAct) {
        if (playSurfaceOpen() && activeStream_->connectionId == connectionId) {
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
            const models::ScreenStreamDto& stream = *state.stream;
            const bool wantVideo =
                state.video.on == QLatin1String("self") && stream.video.has_value();
            const bool wantAudio =
                state.audio.on == QLatin1String("self") && stream.audio.has_value();

            if (!wantVideo) {
                if (activeStream_->decoder != nullptr || activeStream_->hasVideo) {
                    stopVideoDecoderOn(*activeStream_);
                }
            } else if (stream.video.has_value() && activeStream_->maxFrameBytes > 0U) {
                const models::StreamVideoDto& video = *stream.video;
                const bool paramsChanged = activeStream_->decoder == nullptr ||
                                           activeStream_->videoCodec != video.codec ||
                                           activeStream_->videoFps != video.fps ||
                                           activeStream_->videoHdr10 != video.isHdr10();
                if (paramsChanged) {
                    if (activeStream_->decoder != nullptr) { stopVideoDecoderOn(*activeStream_); }
                    activeStream_->decoderLink->life.fetch_add(1U, std::memory_order_release);
                    if (startVideoDecoderOn(*activeStream_, connectionId, video)) {
                        activeStream_->hasVideo = true;
                        hadFirstFrame_ = false;
                        lastFrameMs_ = steadyNowMs();
                        if (activeStream_->receiver != nullptr) { activeStream_->receiver->wake(); }
                    }
                }
            }

            if (!wantAudio) {
                if (activeStream_->audio != nullptr || activeStream_->hasAudio) {
                    stopAudioOutputOn(*activeStream_);
                }
            } else if (activeStream_->audio == nullptr) {
                startAudioOutputOn(*activeStream_, connectionId, activeStream_->hasVideo);
            }
            updateHousekeepingCadence();
        } else if (state.stream.has_value()) {
            startStream(connectionId, *state.stream);
        }
        break;
    case dish::screen::ViewerStep::ReopenNewStream:
        if (state.stream.has_value()) { startStream(connectionId, *state.stream); }
        break;
    }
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
        video.isHdr10(), active.maxFrameBytes);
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
    active.audio = std::make_unique<ScreenAudioOutput>(
        *active.soundLink,
        [this] {
            QMetaObject::invokeMethod(
                this, [this] { handleAudioDeviceLost(); }, Qt::QueuedConnection);
        },
        priority_, active.audioWakeFd);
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
    active.hasAudio = true;
    return true;
}

void ScreenSessionManager::stopAudioOutputOn(ActiveStream& active) {
    if (active.audio != nullptr) {
        active.audio->stop();
        active.audio.reset();
    }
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
    telemetryMailbox_.reset();
    hadFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    endFetchDispatched_ = false;
    if (clearExchange) { frameExchange_.clear(); }
    updateSoundAloneTrayState();
    updatePictureWakeHold();
    updateHousekeepingCadence();
}

void ScreenSessionManager::releaseOtherActiveStream(const QString& incomingConnId) {
    if (activeStream_ == nullptr || activeStream_->connectionId == incomingConnId ||
        activeStream_->releaseSent) {
        return;
    }
    const QString prevConn = activeStream_->connectionId;
    const auto snap = buildSnapshot(prevConn);
    if (activeStream_->hasVideo) {
        activeStream_->releaseSent = true;
        sendSparseWrite(prevConn,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::StopPicture, snap),
                        /*soundOnlyAct=*/false);
    } else if (activeStream_->hasAudio) {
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
    stopActiveStream(true);
    records_[connId].localPictureEnd = dish::screen::PlayEndKind::CouldNotShow;
    records_[connId].localEndingSinceMs = steadyNowMs();
    const auto snap = buildSnapshot(connId);
    sendSparseWrite(connId,
                    dish::screen::screenWriteFor(dish::screen::PlayAct::LeavePlaySurface, snap),
                    /*soundOnlyAct=*/false);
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
    models::ViewerOfferDto offer;
    offer.port = mediaPort;
    offer.salt = QString::fromStdString(identity_.saltHex());
    offer.aead.push_back(QStringLiteral("chacha20poly1305"));
    if (dish::screen::hasHardwareAes()) { offer.aead.push_front(QStringLiteral("aes256gcm")); }
    for (const ProbedVideoCodec& probed : videoCaps_.codecs) {
        if (probed.backends.empty()) { continue; }
        models::ViewerVideoOfferDto vOffer;
        vOffer.codec = QString::fromStdString(probed.wireName);
        vOffer.maxWidth = 3840;
        vOffer.maxHeight = 2160;
        vOffer.maxFps = 120;
        vOffer.hdr10 = probed.hdr10;
        offer.video.push_back(std::move(vOffer));
    }
    offer.audio.codecs = QStringList{QStringLiteral("opus")};
    offer.audio.maxChannels = 2;

    int displayWidth = 1920;
    int displayHeight = 1080;
    int refreshHz = 60;
    if (const QScreen* screen = QGuiApplication::primaryScreen(); screen != nullptr) {
        const QSize logical = screen->size();
        const double dpr = screen->devicePixelRatio();
        const int physW = static_cast<int>(std::lround(static_cast<double>(logical.width()) * dpr));
        const int physH =
            static_cast<int>(std::lround(static_cast<double>(logical.height()) * dpr));
        if (physW > 0 && physH > 0) {
            displayWidth = physW;
            displayHeight = physH;
        }
        const double rate = screen->refreshRate();
        if (rate >= 24.0 && rate <= 480.0) { refreshHz = static_cast<int>(std::lround(rate)); }
    }
    const DisplayColorProbe displayColor = probePrimaryDisplayColor();
    offer.display.width = displayWidth;
    offer.display.height = displayHeight;
    offer.display.refreshHz = refreshHz;
    offer.display.hdr10 = displayColor.hdr10;
    offer.display.maxLuminanceNits = displayColor.maxLuminanceNits;

    offer.link = QStringLiteral("wifi");
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(connectionId)) {
            offer.link = detectLinkTypeForPeer(conn->server().ip);
        }
    }
    return offer;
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
        playSurfaceOpen() && activeStream_->connectionId == connectionId;

    if (hooks_.bindUnboundPads) {
        const auto bound = hooks_.bindUnboundPads(connectionId);
        if (!bound.empty() && !openingSurfaceHere && !alreadyShowingHere) {
            notifyBindingsMade(connectionId, bound);
        }
    }

    if (openingSurfaceHere) { releaseOtherActiveStream(connectionId); }
    sendSparseWrite(connectionId, write, /*soundOnlyAct=*/false);
    if (alreadyShowingHere) { Q_EMIT raisePlayWindowRequested(); }
}

void ScreenSessionManager::showScreenHere(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    records_[connectionId].localPictureEnd = dish::screen::PlayEndKind::None;
    const bool alreadyShowingHere =
        playSurfaceOpen() && activeStream_->connectionId == connectionId;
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
        releaseOtherActiveStream(connectionId);
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOn, snap),
                        /*soundOnlyAct=*/true);
    } else if (route == QLatin1String("picture")) {
        records_[connectionId].mutedLocally = false;
        pausedSoundConnectionId_.clear();
        const bool askingSoundForLocalPicture =
            playSurfaceOpen() && activeStream_->connectionId == connectionId;
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundHereOff, snap),
                        /*soundOnlyAct=*/askingSoundForLocalPicture);
    } else if (route == QLatin1String("none")) {
        records_[connectionId].mutedLocally = true;
        pausedSoundConnectionId_.clear();
        sendSparseWrite(connectionId,
                        dish::screen::screenWriteFor(dish::screen::PlayAct::SoundOff, snap),
                        /*soundOnlyAct=*/false);
    }
}

void ScreenSessionManager::closeApp(const QString& connectionId, const QString& appId, bool force) {
    if (wifi_ == nullptr || connectionId.isEmpty() || appId.isEmpty()) { return; }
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
    if (!playSurfaceOpen()) { return; }
    const QString connId = activeStream_->connectionId;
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
                    playSurfaceOpen() && activeStream_->connectionId == id);
        card.insert(QStringLiteral("canShowHere"),
                    snap.connection == dish::screen::PcConnectionIssue::Connected &&
                        snap.screenGranted &&
                        (videoPlace == dish::screen::PlaceOn::Other ||
                         videoPlace == dish::screen::PlaceOn::Cast));
        card.insert(QStringLiteral("canSoundWithScreen"),
                    snap.connection == dish::screen::PcConnectionIssue::Connected &&
                        actions.soundOffEverywhere && !actions.soundNotSupported);
        cards.push_back(card);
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
            QVariantMap trRow;
            trRow.insert(QStringLiteral("id"), t.id);
            trRow.insert(QStringLiteral("name"), t.name);
            targetRows.push_back(trRow);
        }
    }
    out.insert(QStringLiteral("targets"), targetRows);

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

    const bool showingHere = playSurfaceOpen() && activeStream_->connectionId == connectionId;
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

} // namespace dish::source::screen
