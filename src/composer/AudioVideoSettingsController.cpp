// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AudioVideoSettingsController.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/model/Protocol.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenDecisions.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QHostAddress>
#include <QMetaObject>
#include <QNetworkInterface>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace dish::composer {

namespace {

constexpr std::int64_t kReconfigureSafetyTimeoutMs = 6'000LL;
constexpr std::int64_t kTransientNoticeMs = dish::screen::kPlayBannerTransientMs;

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString detectLinkTypeForPeer(const QString& peerIp) {
    const auto peer = source::screen::makeIpv4Peer(peerIp.toStdString(), proto::kDefaultScreenPort);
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

void clearVideoFields(dish::screen::StreamSettingsOverride& ov) noexcept {
    ov.resolution.reset();
    ov.maxWidth.reset();
    ov.maxHeight.reset();
    ov.maxFps.reset();
    ov.hdr.reset();
    ov.maxBitrateKbps.reset();
    ov.pacing.reset();
    ov.codec.reset();
    ov.chroma.reset();
    ov.displayStrategy.reset();
    ov.sessionMode.reset();
}

void clearAudioFields(dish::screen::StreamSettingsOverride& ov) noexcept {
    ov.audioChannels.reset();
    ov.soundStrategy.reset();
}

void mergeVideoFields(dish::screen::StreamSettingsOverride& dst,
                      const dish::screen::StreamSettingsOverride& src) noexcept {
    if (src.hasResolutionOverride()) {
        dst.resolution = src.resolution;
        dst.maxWidth = src.maxWidth;
        dst.maxHeight = src.maxHeight;
    }
    if (src.maxFps.has_value()) { dst.maxFps = src.maxFps; }
    if (src.hdr.has_value()) { dst.hdr = src.hdr; }
    if (src.maxBitrateKbps.has_value()) { dst.maxBitrateKbps = src.maxBitrateKbps; }
    if (src.pacing.has_value()) { dst.pacing = src.pacing; }
    if (src.codec.has_value()) { dst.codec = src.codec; }
    if (src.chroma.has_value()) { dst.chroma = src.chroma; }
    if (src.displayStrategy.has_value()) { dst.displayStrategy = src.displayStrategy; }
    if (src.sessionMode.has_value()) { dst.sessionMode = src.sessionMode; }
    dst.clamp();
}

void mergeAudioFields(dish::screen::StreamSettingsOverride& dst,
                      const dish::screen::StreamSettingsOverride& src) noexcept {
    if (src.audioChannels.has_value()) { dst.audioChannels = src.audioChannels; }
    if (src.soundStrategy.has_value()) { dst.soundStrategy = src.soundStrategy; }
    dst.clamp();
}

} // namespace

AudioVideoSettingsController::AudioVideoSettingsController(
    net::WifiConnectionManager* wifi, source::StreamQuickSettingsStore* store,
    const source::screen::VideoCapabilities* videoCaps, QObject* parent)
    : QObject(parent), wifi_(wifi), store_(store), videoCaps_(videoCaps) {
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

    // DESK-EDGE-17: wire Wayland persistent wp_color_management_output_v1
    // `image_description_changed` callback to refresh display capabilities.
    QPointer<AudioVideoSettingsController> selfPtr(this);
    source::screen::setDisplayCapabilitiesChangedCallback([selfPtr]() {
        if (selfPtr != nullptr) { selfPtr->onDisplayTopologyChanged(); }
    });

    // DESK-EDGE-09: run bounded (<= 250 ms) PipeWire default-sink probe off
    // the GUI thread so startup and viewer offers know the endpoint's default
    // channel layout without ever blocking the UI event loop.
    refreshAudioOutputProbeAsync();
}

AudioVideoSettingsController::~AudioVideoSettingsController() {
    probeCancelled_.store(true, std::memory_order_release);
    source::screen::setDisplayCapabilitiesChangedCallback({});
    if (audioProbeThread_.joinable()) { audioProbeThread_.join(); }
}

void AudioVideoSettingsController::refreshAudioOutputProbeAsync() {
    if (audioProbeThread_.joinable()) { audioProbeThread_.join(); }
    probeCancelled_.store(false, std::memory_order_release);
    QPointer<AudioVideoSettingsController> selfPtr(this);
    audioProbeThread_ = std::thread([this, selfPtr]() {
        const DishPipeWireSinkInfo info =
            source::screen::ScreenAudioOutput::probeDefaultOutputSink(250U);
        if (probeCancelled_.load(std::memory_order_acquire) || !info.valid) { return; }
        const int ch =
            (info.channels == 8U || info.channels == 6U) ? static_cast<int>(info.channels) : 2;
        const QString desc = QString::fromUtf8(info.description);
        QMetaObject::invokeMethod(
            this,
            [selfPtr, ch, desc]() {
                auto* const self = selfPtr.data();
                if (self == nullptr) { return; }
                const bool changed =
                    self->probedAudioChannels_ != ch || self->probedAudioOutputName_ != desc;
                self->probedAudioChannels_ = ch;
                self->probedAudioOutputName_ = desc;
                if (changed) { Q_EMIT self->streamSettingsChanged(); }
            },
            Qt::QueuedConnection);
    });
}

void AudioVideoSettingsController::hookScreenSignals(QScreen* screen) {
    if (screen == nullptr) { return; }
    QObject::connect(screen, &QScreen::refreshRateChanged, this,
                     &AudioVideoSettingsController::onDisplayTopologyChanged, Qt::UniqueConnection);
    QObject::connect(screen, &QScreen::geometryChanged, this,
                     &AudioVideoSettingsController::onDisplayTopologyChanged, Qt::UniqueConnection);
}

void AudioVideoSettingsController::onDisplayTopologyChanged() {
    source::screen::invalidateDisplayColorProbeCache();
    Q_EMIT displayCapabilitiesChanged();
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::setActivePlayScreen(QScreen* screen) {
    if (activePlayScreen_.data() == screen) { return; }
    activePlayScreen_ = screen;
    hookScreenSignals(screen);
    onDisplayTopologyChanged();
}

dish::screen::DisplayProbeSnapshot AudioVideoSettingsController::currentDisplayProbe() const {
    const source::screen::DisplayColorProbeInfo probe =
        source::screen::probeDisplayColorForScreen(activePlayScreen_.data());
    dish::screen::DisplayProbeSnapshot snap;
    snap.width = probe.width;
    snap.height = probe.height;
    snap.refreshHz = probe.refreshHz;
    snap.hdr10 = probe.hdr10;
    snap.maxLuminanceNits = probe.maxLuminanceNits;
    if (videoCaps_ != nullptr) {
        snap.av1Supported = videoCaps_->supports(source::screen::VideoCodecId::Av1);
        snap.hevcSupported = videoCaps_->supports(source::screen::VideoCodecId::Hevc);
        snap.hdr10DecodeSupported =
            videoCaps_->hdr10Supported(source::screen::VideoCodecId::Hevc) ||
            videoCaps_->hdr10Supported(source::screen::VideoCodecId::Av1);
        for (const auto& c : videoCaps_->codecs) {
            if (c.chroma444) {
                snap.chroma444Supported = true;
                break;
            }
        }
    }
    snap.maxAudioChannels =
        (probedAudioChannels_ == 8 || probedAudioChannels_ == 6) ? probedAudioChannels_ : 2;
    return snap;
}

std::optional<models::HostScreenCapabilitiesDto>
AudioVideoSettingsController::hostScreenCapsFor(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return std::nullopt; }
    const auto* conn = wifi_->get(pcId);
    if (conn == nullptr) { return std::nullopt; }
    const auto& optCaps = conn->lastCapabilities();
    if (!optCaps.has_value() || !optCaps->hasHostScreen) { return std::nullopt; }
    return optCaps->hostScreenDetail;
}

HostStreamCapabilitiesView
AudioVideoSettingsController::hostStreamCapabilitiesFor(const QString& pcId) const {
    HostStreamCapabilitiesView out;
    const auto optScr = hostScreenCapsFor(pcId);
    if (!optScr.has_value() || !optScr->hasD103Metadata) {
        out.known = false;
        out.liveReconfigureSupported = true;
        return out;
    }
    const auto& scr = *optScr;
    int maxEncW = 0;
    int maxEncH = 0;
    for (const auto& enc : scr.encoders) {
        if (enc.maxWidth > maxEncW) { maxEncW = enc.maxWidth; }
        if (enc.maxHeight > maxEncH) { maxEncH = enc.maxHeight; }
    }
    out.known = true;
    out.codecs = scr.codecs;
    out.chroma444 = scr.chroma444;
    out.pyrowave = scr.pyrowave;
    out.hdr10Supported = scr.hdr10Supported;
    out.virtualDisplayMaxWidth = scr.virtualDisplayMaxWidth;
    out.virtualDisplayMaxHeight = scr.virtualDisplayMaxHeight;
    out.virtualDisplayMaxRefreshHz = scr.virtualDisplayMaxRefreshHz;
    out.physicalMaxRefreshHz = scr.physicalMaxRefreshHz;
    out.maxEncoderWidth = maxEncW;
    out.maxEncoderHeight = maxEncH;
    out.liveReconfigureSupported = scr.liveReconfigureSupported;
    out.pacingModes = scr.pacingModes;
    return out;
}

dish::screen::StreamQuickSettings AudioVideoSettingsController::quickSettings() const {
    return store_ != nullptr ? store_->current() : dish::screen::StreamQuickSettings{};
}

dish::screen::ResolvedStreamSettings
AudioVideoSettingsController::resolvedStreamSettingsFor(const QString& pcId, const QString& appId,
                                                        bool includeLive) const {
    const auto display = currentDisplayProbe();
    const auto liveOpt = includeLive ? liveSessionOverride_ : std::nullopt;
    if (store_ != nullptr) { return store_->resolve(display, pcId, appId, liveOpt); }
    return dish::screen::resolveStreamSettings(display, dish::screen::StreamQuickSettings{},
                                               std::nullopt, std::nullopt, liveOpt);
}

std::optional<dish::screen::StreamSettingsOverride>
AudioVideoSettingsController::pcStreamOverride(const QString& pcId) const {
    return store_ != nullptr ? store_->pcOverride(pcId) : std::nullopt;
}

void AudioVideoSettingsController::setPcStreamOverride(
    const QString& pcId, const dish::screen::StreamSettingsOverride& overrideVal) {
    if (store_ == nullptr || pcId.isEmpty()) { return; }
    store_->setPcOverride(pcId, overrideVal);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::resetPcStreamOverride(const QString& pcId) {
    if (store_ == nullptr || pcId.isEmpty()) { return; }
    store_->resetPcOverride(pcId);
    Q_EMIT streamSettingsChanged();
}

bool AudioVideoSettingsController::hasPcStreamOverride(const QString& pcId) const {
    return store_ != nullptr && store_->hasPcOverride(pcId);
}

std::optional<dish::screen::StreamSettingsOverride>
AudioVideoSettingsController::gameStreamOverride(const QString& pcId, const QString& appId) const {
    return store_ != nullptr ? store_->gameOverride(pcId, appId) : std::nullopt;
}

void AudioVideoSettingsController::setGameStreamOverride(
    const QString& pcId, const QString& appId,
    const dish::screen::StreamSettingsOverride& overrideVal) {
    if (store_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    store_->setGameOverride(pcId, appId, overrideVal);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::resetGameStreamOverride(const QString& pcId,
                                                           const QString& appId) {
    if (store_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    store_->resetGameOverride(pcId, appId);
    Q_EMIT streamSettingsChanged();
}

bool AudioVideoSettingsController::hasGameStreamOverride(const QString& pcId,
                                                         const QString& appId) const {
    return store_ != nullptr && store_->hasGameOverride(pcId, appId);
}

void AudioVideoSettingsController::clearLiveSessionOverride() {
    liveSessionOverride_.reset();
    reconfigureStatus_.clear();
    reconfigureNoticeKind_ = ReconfigureNoticeKind::None;
    reconfigureStartedMs_ = 0;
    reconfigureNoticeUntilMs_ = 0;
}

void AudioVideoSettingsController::setQuickSettings(
    const dish::screen::StreamQuickSettings& settings, const QString& activePcId,
    const QString& activeAppId) {
    const auto before = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    if (store_ != nullptr) { store_->update(settings); }
    const auto after = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    Q_EMIT liveSettingsChanged(before, after);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::applyLiveStreamSettings(
    const dish::screen::StreamSettingsOverride& patch, const QString& activePcId,
    const QString& activeAppId) {
    const auto before = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    dish::screen::StreamSettingsOverride nextLive =
        liveSessionOverride_.value_or(dish::screen::StreamSettingsOverride{});
    nextLive.mergeFrom(patch);
    liveSessionOverride_ = nextLive;
    const auto after = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    Q_EMIT liveSettingsChanged(before, after);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::applyLiveVideoSettings(
    const dish::screen::StreamSettingsOverride& videoPatch, const QString& activePcId,
    const QString& activeAppId) {
    dish::screen::StreamSettingsOverride cleanPatch = videoPatch;
    clearAudioFields(cleanPatch);
    applyLiveStreamSettings(cleanPatch, activePcId, activeAppId);
}

void AudioVideoSettingsController::applyLiveAudioSettings(
    const dish::screen::StreamSettingsOverride& audioPatch, const QString& activePcId,
    const QString& activeAppId) {
    dish::screen::StreamSettingsOverride cleanPatch = audioPatch;
    clearVideoFields(cleanPatch);
    applyLiveStreamSettings(cleanPatch, activePcId, activeAppId);
}

void AudioVideoSettingsController::resetLiveStreamSettings(const QString& activePcId,
                                                           const QString& activeAppId) {
    const auto before = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    liveSessionOverride_.reset();
    const auto after = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    Q_EMIT liveSettingsChanged(before, after);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::resetLiveVideoSettings(const QString& activePcId,
                                                          const QString& activeAppId) {
    const auto before = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    if (liveSessionOverride_.has_value()) {
        clearVideoFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    const auto after = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    Q_EMIT liveSettingsChanged(before, after);
    Q_EMIT streamSettingsChanged();
}

void AudioVideoSettingsController::resetLiveAudioSettings(const QString& activePcId,
                                                          const QString& activeAppId) {
    const auto before = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    if (liveSessionOverride_.has_value()) {
        clearAudioFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    const auto after = resolvedStreamSettingsFor(activePcId, activeAppId, /*includeLive=*/true);
    Q_EMIT liveSettingsChanged(before, after);
    Q_EMIT streamSettingsChanged();
}

bool AudioVideoSettingsController::saveLiveSettingsForGame(const QString& pcId,
                                                           const QString& appId) {
    if (store_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return false; }
    const auto baseNoGame = dish::screen::resolveStreamSettings(
        currentDisplayProbe(), store_->global(), store_->pcOverride(pcId));
    const auto currentLive = resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true);
    const auto diff = dish::screen::StreamSettingsOverride::diffFromBase(baseNoGame.effective,
                                                                         currentLive.effective);
    store_->setGameOverride(pcId, appId, diff);
    liveSessionOverride_.reset();
    Q_EMIT streamSettingsChanged();
    return true;
}

bool AudioVideoSettingsController::saveLiveSettingsForPc(const QString& pcId) {
    if (store_ == nullptr || pcId.isEmpty()) { return false; }
    const auto display = currentDisplayProbe();
    auto clampedGlobal = store_->global();
    clampedGlobal.clamp();
    const auto pcPlusLive = dish::screen::resolveStreamSettings(
        display, clampedGlobal, store_->pcOverride(pcId), std::nullopt, liveSessionOverride_);
    const auto diff =
        dish::screen::StreamSettingsOverride::diffFromBase(clampedGlobal, pcPlusLive.effective);
    store_->setPcOverride(pcId, diff);
    liveSessionOverride_.reset();
    Q_EMIT streamSettingsChanged();
    return true;
}

bool AudioVideoSettingsController::saveLiveVideoForGame(const QString& pcId, const QString& appId) {
    if (store_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return false; }
    auto target =
        store_->gameOverride(pcId, appId).value_or(dish::screen::StreamSettingsOverride{});
    if (liveSessionOverride_.has_value()) {
        mergeVideoFields(target, *liveSessionOverride_);
        clearVideoFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    store_->setGameOverride(pcId, appId, target);
    Q_EMIT streamSettingsChanged();
    return true;
}

bool AudioVideoSettingsController::saveLiveVideoForPc(const QString& pcId) {
    if (store_ == nullptr || pcId.isEmpty()) { return false; }
    auto target = store_->pcOverride(pcId).value_or(dish::screen::StreamSettingsOverride{});
    if (liveSessionOverride_.has_value()) {
        mergeVideoFields(target, *liveSessionOverride_);
        clearVideoFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    store_->setPcOverride(pcId, target);
    Q_EMIT streamSettingsChanged();
    return true;
}

bool AudioVideoSettingsController::saveLiveAudioForGame(const QString& pcId, const QString& appId) {
    if (store_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return false; }
    auto target =
        store_->gameOverride(pcId, appId).value_or(dish::screen::StreamSettingsOverride{});
    if (liveSessionOverride_.has_value()) {
        mergeAudioFields(target, *liveSessionOverride_);
        clearAudioFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    store_->setGameOverride(pcId, appId, target);
    Q_EMIT streamSettingsChanged();
    return true;
}

bool AudioVideoSettingsController::saveLiveAudioForPc(const QString& pcId) {
    if (store_ == nullptr || pcId.isEmpty()) { return false; }
    auto target = store_->pcOverride(pcId).value_or(dish::screen::StreamSettingsOverride{});
    if (liveSessionOverride_.has_value()) {
        mergeAudioFields(target, *liveSessionOverride_);
        clearAudioFields(*liveSessionOverride_);
        if (liveSessionOverride_->isEmpty()) { liveSessionOverride_.reset(); }
    }
    store_->setPcOverride(pcId, target);
    Q_EMIT streamSettingsChanged();
    return true;
}

void AudioVideoSettingsController::removePc(const QString& pcId) {
    if (store_ != nullptr) { store_->removePc(pcId); }
}

void AudioVideoSettingsController::migratePcId(const QString& oldId, const QString& newId) {
    if (store_ != nullptr) { store_->migratePcId(oldId, newId); }
}

void AudioVideoSettingsController::beginReconfigure(const QString& status) {
    reconfigureStatus_ = status;
    reconfigureNoticeKind_ = ReconfigureNoticeKind::None;
    reconfigureStartedMs_ = steadyNowMs();
}

void AudioVideoSettingsController::finishReconfigure(ReconfigureNoticeKind notice) {
    reconfigureStatus_.clear();
    reconfigureStartedMs_ = 0;
    reconfigureNoticeKind_ = notice;
    reconfigureNoticeUntilMs_ =
        notice != ReconfigureNoticeKind::None ? (steadyNowMs() + kTransientNoticeMs) : 0;
}

bool AudioVideoSettingsController::tickReconfigureTimeouts() {
    const std::int64_t now = steadyNowMs();
    bool changed = false;
    if (!reconfigureStatus_.isEmpty() && reconfigureStartedMs_ > 0 &&
        (now - reconfigureStartedMs_) >= kReconfigureSafetyTimeoutMs) {
        reconfigureStatus_.clear();
        reconfigureStartedMs_ = 0;
        changed = true;
    }
    if (reconfigureNoticeKind_ != ReconfigureNoticeKind::None && reconfigureNoticeUntilMs_ > 0 &&
        now >= reconfigureNoticeUntilMs_) {
        reconfigureNoticeKind_ = ReconfigureNoticeKind::None;
        reconfigureNoticeUntilMs_ = 0;
        changed = true;
    }
    return changed;
}

models::ViewerOfferDto
AudioVideoSettingsController::buildViewerOffer(const QString& connectionId, int mediaPort,
                                               const std::string& saltHex) const {
    const dish::screen::DisplayProbeSnapshot display = currentDisplayProbe();
    const int offeredMaxFps = std::max(240, display.refreshHz);

    models::ViewerOfferDto offer;
    offer.port = mediaPort;
    offer.salt = QString::fromStdString(saltHex);
    offer.aead.push_back(QStringLiteral("chacha20poly1305"));
    if (dish::screen::hasHardwareAes()) { offer.aead.push_front(QStringLiteral("aes256gcm")); }
    if (videoCaps_ != nullptr) {
        for (const source::screen::ProbedVideoCodec& probed : videoCaps_->codecs) {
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
    }
    // ERR-WIRE-01 / AUD-6: always advertise maxChannels=8 + probed endpoint
    // preferredChannels + top-level liveAudioSwitch=true.
    const auto audioOffer = reducer::buildViewerAudioOffer(probedAudioChannels_);
    offer.audio.codecs = QStringList{QStringLiteral("opus")};
    offer.audio.maxChannels = audioOffer.maxChannels;
    offer.audio.preferredChannels = audioOffer.preferredChannels;
    offer.liveAudioSwitch = audioOffer.liveAudioSwitch;
    offer.cursor = true;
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

QJsonObject AudioVideoSettingsController::serializeQuickSettingsJson(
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

models::ScreenWriteRequest AudioVideoSettingsController::buildLiveQuickSettingsWrite(
    const dish::screen::ResolvedStreamSettings& resolved, bool clientChroma444Supported,
    bool streamHasVideo) {
    models::ScreenWriteRequest req;
    // AUD-11 / DESK-EDGE-13: NEVER inject video:"self" during Sound-Alone!
    if (streamHasVideo) { req.video = QStringLiteral("self"); }
    req.quickSettings = serializeQuickSettingsJson(resolved, clientChroma444Supported);
    req.sessionMode = QString::fromLatin1(
        dish::screen::sessionModeWireToken(resolved.effective.sessionMode).data());
    return req;
}

moonrtsp::StreamConfig AudioVideoSettingsController::buildMoonlightStreamConfig(
    const dish::screen::ResolvedStreamSettings& r,
    const source::screen::VideoCapabilities& videoCaps) {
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
        cfg.bitStreamFormat = videoCaps.supports(source::screen::VideoCodecId::Av1)    ? 2
                              : videoCaps.supports(source::screen::VideoCodecId::Hevc) ? 1
                                                                                       : 0;
    }
    cfg.hdr10 = r.resolvedHdr10;
    const bool clientChroma444 =
        std::any_of(videoCaps.codecs.begin(), videoCaps.codecs.end(),
                    [](const source::screen::ProbedVideoCodec& c) { return c.chroma444; });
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

} // namespace dish::composer
