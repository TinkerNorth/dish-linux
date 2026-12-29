// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/StreamTelemetryCollector.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace dish::composer {

void StreamTelemetryCollector::reset() noexcept {
    mailbox_.reset();
    metadata_ = {};
    lossHistory_ = {};
    lossHistoryCount_ = 0U;
    lossHistoryHead_ = 0U;
    hasLossSample_ = false;
    rollingLossPercent_ = 0.0;
}

void StreamTelemetryCollector::updateMetadata(
    const std::optional<models::CapabilitiesDto>& hostCaps, const models::ScreenStateDto& state) {
    StreamDescriptorMetadata meta{};
    if (hostCaps.has_value()) {
        const auto& scr = hostCaps->hostScreenDetail;
        const auto& snd = hostCaps->hostSoundDetail;
        meta.strategyActive =
            dish::screen::parseHostDisplayStrategy(scr.strategyActive.toStdString());
        if (meta.strategyActive == dish::screen::HostDisplayStrategy::Unknown) {
            meta.strategyActive =
                dish::screen::parseHostDisplayStrategy(scr.strategyConfigured.toStdString());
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
    metadata_ = std::move(meta);
}

void StreamTelemetryCollector::recordLossSample(std::uint64_t shown, std::uint64_t lost) noexcept {
    const std::size_t cap = lossHistory_.size();
    if (lossHistoryCount_ > 0U) {
        const std::size_t oldestIdx = (lossHistoryHead_ + cap - lossHistoryCount_) % cap;
        const auto& oldest = lossHistory_[oldestIdx];
        const std::uint64_t dShown = shown >= oldest.shown ? (shown - oldest.shown) : 0ULL;
        const std::uint64_t dLost = lost >= oldest.lost ? (lost - oldest.lost) : 0ULL;
        const std::uint64_t total = dShown + dLost;
        if (total > 0ULL) {
            hasLossSample_ = true;
            rollingLossPercent_ = (static_cast<double>(dLost) * 100.0) / static_cast<double>(total);
        }
    }
    lossHistory_[lossHistoryHead_] = LossSample{shown, lost};
    lossHistoryHead_ = (lossHistoryHead_ + 1U) % cap;
    if (lossHistoryCount_ < cap) { ++lossHistoryCount_; }
}

void StreamTelemetryCollector::publish(const dish::screen::ViewerCounters* counters,
                                       const source::screen::PictureStats& pictureStats,
                                       bool videoHdr10) noexcept {
    if (counters == nullptr) {
        mailbox_.reset();
        return;
    }
    constexpr auto kRelaxed = std::memory_order_relaxed;
    const auto& c = *counters;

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
    pod.fps =
        shownFps > 0ULL ? static_cast<std::uint32_t>(shownFps) : ((pictureStats.fps10x + 5U) / 10U);
    pod.bitrateBps = c.bitsPerSecond.load(kRelaxed);
    pod.lossPerMillionRaw = c.lossPerMillion.load(kRelaxed);
    pod.jitterUs = c.jitterUs.load(kRelaxed);
    pod.framesDropped = c.framesDropped.load(kRelaxed);
    pod.codec = metadata_.codec;
    const bool wireHdr10 = c.hdr10Active.load(kRelaxed) || videoHdr10;
    pod.hdr = wireHdr10 ? dish::screen::ScreenHdrProfile::Hdr10 : metadata_.hdr;
    pod.hdrActive = (wireHdr10 || pod.hdr == dish::screen::ScreenHdrProfile::Hdr10) ? 1U : 0U;
    pod.displayMode = metadata_.displayMode;
    pod.strategyActive = metadata_.strategyActive;
    pod.soundStrategyActive = metadata_.soundStrategyActive;
    pod.virtualRefreshHz = metadata_.virtualRefreshHz;
    pod.videoWidth = pictureStats.width > 0U ? pictureStats.width : metadata_.videoWidth;
    pod.videoHeight = pictureStats.height > 0U ? pictureStats.height : metadata_.videoHeight;
    pod.softwareEncoder = metadata_.softwareEncoder ? 1U : 0U;
    pod.setEncoderName(metadata_.encoderBackend);

    mailbox_.publish(pod);
}

void StreamTelemetryCollector::syncCursorMailbox(const dish::screen::ViewerCounters* counters,
                                                 source::screen::VideoFrameExchange& frameExchange,
                                                 std::uint32_t& lastSyncedVer) noexcept {
    if (counters == nullptr) { return; }
    const auto& src = counters->cursorMailbox;
    const std::uint32_t ver = src.version();
    if (ver == lastSyncedVer) { return; }
    dish::screen::CursorShapeSnapshot snap{};
    if (!src.read(snap)) { return; }
    lastSyncedVer = ver;
    if (!snap.active) {
        frameExchange.cursorMailbox().clear();
    } else if (snap.isCustomRgba && snap.rgbaBytes > 0U) {
        frameExchange.cursorMailbox().publishCustomRgba(
            snap.visible, snap.x, snap.y, snap.shapeGen, snap.width, snap.height, snap.hotspotX,
            snap.hotspotY, snap.rgba.data(), snap.rgbaBytes);
    } else {
        frameExchange.cursorMailbox().publishStandard(snap.visible, snap.x, snap.y, snap.shapeGen,
                                                      snap.standardShapeId);
    }
}

} // namespace dish::composer
