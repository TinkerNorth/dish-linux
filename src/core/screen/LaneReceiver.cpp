// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/LaneReceiver.h"

#include "core/screen/ScreenTelemetry.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace dish::screen {

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;
constexpr std::uint64_t kBitsPerByte = 8U;
constexpr std::uint32_t kAckMaskBits = 32U;

constexpr std::uint32_t low32(std::uint64_t value) noexcept {
    return static_cast<std::uint32_t>(value & 0xFFFFFFFFULL);
}

} // namespace

LaneReceiver::LaneReceiver(const StreamOffer& offer, const StreamKeys& keys, DecoderLink& decoder,
                           SoundLink& sound, ViewerCounters& counters, const LanePort& port)
    : decoder_(decoder), sound_(sound), counters_(counters), port_(port),
      frames_(offer.maxFrameBytes), hasPicture_(offer.maxFrameBytes != 0U),
      reportEveryFrames_(std::max(offer.reportEveryFrames, 1U)),
      frameIntervalUs_(offer.frameIntervalUs != 0U ? offer.frameIntervalUs : 16'667U),
      audioChannels_((offer.audioChannels == 6U || offer.audioChannels == 8U) ? offer.audioChannels
                                                                              : 2U) {
    armed_ = up_.arm(offer.cipher, keys.up, offer.streamId) &&
             down_.arm(offer.cipher, keys.down, offer.streamId);
    counters_.hdr10Active.store(offer.hdr10, kRelaxed);
}

void LaneReceiver::onDatagram(std::uint8_t* datagram, std::size_t len,
                              std::uint64_t nowUs) noexcept {
    std::uint64_t number = 0U;
    if (ended_ || !down_.readHeader(datagram, len, number) || !window_.mayAccept(number)) {
        return;
    }
    const std::uint8_t* innerPtr = nullptr;
    std::size_t innerLen = 0;
    if (!down_.open(datagram, len, innerPtr, innerLen)) { return; }
    const bool isFirstPacket = !window_.any();
    window_.accept(number);
    ++received_;
    ++totalReceived_;
    if (isFirstPacket) {
        reportNow_ = true;
        nextPingUs_ = std::max(nextPingUs_, nowUs + kPingUs);
        bucketHighest_.fill(number);
        bucketReceivedSnap_.fill(totalReceived_);
    }
    bucketBytes_[bucket_] += len;
    counters_.heardUs.store(nowUs, kRelaxed);

    const std::span<const std::uint8_t> inner(innerPtr, innerLen);
    switch (mediaKindOf(inner)) {
    case MediaKind::Video:
        onVideo(inner, nowUs);
        break;
    case MediaKind::Audio:
        onAudio(inner, nowUs);
        break;
    case MediaKind::Probe:
        onProbe(inner, len);
        break;
    case MediaKind::Pong:
        onPong(inner, nowUs);
        break;
    case MediaKind::Idle:
        onIdle(inner, nowUs);
        break;
    case MediaKind::End:
        onEnd(inner);
        break;
    case MediaKind::Cursor:
        onCursor(inner);
        break;
    case MediaKind::Unknown:
    case MediaKind::Ping:
    case MediaKind::Report:
    case MediaKind::ProbeAck:
        break;
    }
}

void LaneReceiver::echoAndCheckLate(std::uint32_t sendTimeUs, std::uint64_t nowUs) noexcept {
    echoSendTimeUs_ = sendTimeUs;
    echoAcceptedUs_ = nowUs;
    hasEcho_ = true;

    // Inter-arrival jitter estimate (RFC 3550 fixed-point Q4, zero floats).
    const std::uint32_t offset = low32(nowUs) - sendTimeUs;
    if (!hasPrevTransit_) {
        hasPrevTransit_ = true;
        prevTransitDiff_ = offset;
    } else {
        const std::int32_t transitDelta = clockDiff32(offset, prevTransitDiff_);
        prevTransitDiff_ = offset;
        const std::uint64_t absDelta =
            transitDelta < 0 ? static_cast<std::uint64_t>(-static_cast<std::int64_t>(transitDelta))
                             : static_cast<std::uint64_t>(transitDelta);
        jitterQ4_ = jitterQ4_ - (jitterQ4_ >> 4U) + absDelta;
        const std::uint64_t jitterUs =
            std::min<std::uint64_t>(jitterQ4_ >> 4U, std::numeric_limits<std::uint32_t>::max());
        counters_.jitterUs.store(static_cast<std::uint32_t>(jitterUs), kRelaxed);
    }

    // M8 ("A path that is behind"): track one-way delay against its 10 s
    // minimum on streams that carry a picture, reporting promptly on late
    // arrival and again when lateness clears.
    if (!hasPicture_) { return; }
    if (!hasLateOrigin_) {
        lateClockOrigin_ = offset;
        hasLateOrigin_ = true;
    }
    const auto delay = static_cast<std::int64_t>(clockDiff32(offset, lateClockOrigin_));
    oneWayBaseline_.add(delay, nowUs);
    const std::int64_t baseline = oneWayBaseline_.value(nowUs).value_or(delay);
    const std::uint64_t latenessUs =
        delay > baseline ? static_cast<std::uint64_t>(delay - baseline) : 0U;
    const std::uint64_t lateThresholdUs = std::max(frameIntervalUs_, kLateMinUs);
    const bool isLate = latenessUs > lateThresholdUs;
    if (isLate) {
        if (!pathLate_) {
            pathLate_ = true;
            counters_.pathLate.store(true, kRelaxed);
            reportNow_ = true;
        } else if (nowUs >= lastReportUs_ + frameIntervalUs_) {
            reportNow_ = true;
        }
    } else if (pathLate_) {
        pathLate_ = false;
        counters_.pathLate.store(false, kRelaxed);
        reportNow_ = true;
    }
}

void LaneReceiver::onVideo(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept {
    const auto msg = decodeVideo(inner);
    if (!msg.has_value()) { return; }
    echoAndCheckLate(msg->header.sendTimeUs, nowUs);
    counters_.cannotCapture.store(false, kRelaxed);
    counters_.hdr10Active.store(msg->header.hdr10(), kRelaxed);
    const std::uint32_t capUs = static_cast<std::uint32_t>(msg->header.capture10us) * 10U;
    const std::uint32_t encUs = static_cast<std::uint32_t>(msg->header.encode10us) * 10U;
    counters_.captureUs.store(capUs, kRelaxed);
    counters_.encodeUs.store(encUs, kRelaxed);
    counters_.hostQueueUs.store(computeHostQueueUs(msg->header.captureAgeUs, capUs, encUs),
                                kRelaxed);
    if (frames_.place(msg->header, msg->shard.data(), msg->shard.size(), nowUs) !=
        Placed::Completed) {
        return;
    }
    handOverReady();
    if (pathLate_ || (frames_.completed() - completedAtReport_) >= reportEveryFrames_) {
        reportNow_ = true;
    }
}

void LaneReceiver::handOverReady() noexcept {
    ReadyFrame ready;
    bool any = false;
    while (frames_.nextReady(ready)) { any = decoder_.ready.tryPush(ready) || any; }
    if (any && port_.frameReady != nullptr) { port_.frameReady(port_.context); }
}

void LaneReceiver::onAudio(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept {
    const auto msg = decodeAudio(inner);
    if (!msg.has_value()) { return; }
    echoAndCheckLate(msg->header.sendTimeUs, nowUs);
    const std::uint8_t fallbackCh = audioChannels_.load(std::memory_order_acquire);
    const std::uint8_t pktCh = audioChannelsFromFlags(msg->header.flags, fallbackCh);
    // ERR-WIRE-20: never decode a cross-channel REDUNDANT payload after a live
    // channel-layout transition (e.g. stereo trailing frame under 5.1/7.1).
    const bool layoutChanged = lastAudioChannels_ != 0U && lastAudioChannels_ != pktCh;
    lastAudioChannels_ = pktCh;

    SoundPacket packet;
    packet.seq = msg->header.seq;
    packet.sendTimeUs = msg->header.sendTimeUs;
    packet.primaryBytes = static_cast<std::uint16_t>(msg->primary.size());
    packet.previousBytes =
        layoutChanged ? std::uint16_t{0U} : static_cast<std::uint16_t>(msg->previous.size());
    packet.channels = pktCh;
    packet.pcm16 = msg->header.pcm16;
    if (!msg->primary.empty()) {
        std::memcpy(packet.bytes.data(), msg->primary.data(), msg->primary.size());
    }
    if (!layoutChanged && !msg->previous.empty()) {
        std::memcpy(packet.bytes.data() + msg->primary.size(), msg->previous.data(),
                    msg->previous.size());
    }
    if (sound_.packets.tryPush(packet) && port_.soundReady != nullptr) {
        port_.soundReady(port_.context);
    }
}

void LaneReceiver::onIdle(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept {
    const auto msg = decodeIdle(inner);
    if (!msg.has_value()) { return; }
    echoAndCheckLate(msg->sendTimeUs, nowUs);
    counters_.cannotCapture.store(msg->cannotCapture(), kRelaxed);
    if (hasPicture_) { frames_.sawIdle(msg->newestFrame, nowUs); }
}

void LaneReceiver::onProbe(std::span<const std::uint8_t> inner,
                           std::size_t datagramBytes) noexcept {
    const auto msg = decodeProbe(inner);
    if (!msg.has_value()) { return; }
    const ProbeAckMessage ack{msg->probeId, static_cast<std::uint16_t>(datagramBytes), msg->token};
    const std::size_t written = encodeProbeAck(ack, inner_);
    if (written != 0U) { send(inner_.data(), written); }
}

void LaneReceiver::onPong(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept {
    const auto msg = decodePong(inner);
    if (!msg.has_value()) { return; }
    offset_.take(*msg, nowUs);
    if (offset_.isKnown()) { counters_.roundTripUs.store(offset_.latestRoundTripUs(), kRelaxed); }
}

void LaneReceiver::onEnd(std::span<const std::uint8_t> inner) noexcept {
    const auto msg = decodeEnd(inner);
    if (!msg.has_value()) { return; }
    ended_ = true;
    counters_.endReason.store(msg->reason, kRelaxed);
    counters_.ended.store(true, std::memory_order_release);
}

void LaneReceiver::onCursor(std::span<const std::uint8_t> inner) noexcept {
    const auto msg = decodeCursor(inner);
    if (!msg.has_value()) { return; }
    counters_.cursorVisible.store(msg->visible, kRelaxed);
    counters_.cursorX.store(msg->x, kRelaxed);
    counters_.cursorY.store(msg->y, kRelaxed);
    counters_.cursorShapeGen.store(msg->shapeGen, kRelaxed);
    if (msg->standardShape) {
        counters_.cursorStandardShape.store(msg->standardShapeId, kRelaxed);
        counters_.cursorMailbox.publishStandard(msg->visible, msg->x, msg->y, msg->shapeGen,
                                                msg->standardShapeId);
    } else if (msg->hasShape && !msg->shapeData.empty()) {
        counters_.cursorStandardShape.store(kCursorStandardCustom, kRelaxed);
        const std::uint8_t total = msg->chunkTotal > 0U ? msg->chunkTotal : 1U;
        if (msg->chunkIdx == 0U || msg->shapeGen != cursorAssemblingGen_) {
            cursorAssemblingGen_ = msg->shapeGen;
            cursorAssemblingW_ = msg->width;
            cursorAssemblingH_ = msg->height;
            cursorAssemblingHotX_ = msg->hotspotX;
            cursorAssemblingHotY_ = msg->hotspotY;
            cursorAssemblingTotal_ = total;
            cursorAssemblingGot_ = 0U;
            cursorAssemblingBytes_ = 0U;
        }
        if (msg->chunkIdx == cursorAssemblingGot_ &&
            cursorAssemblingBytes_ + msg->shapeData.size() <= cursorAssemblingRgba_.size()) {
            std::memcpy(cursorAssemblingRgba_.data() + cursorAssemblingBytes_,
                        msg->shapeData.data(), msg->shapeData.size());
            cursorAssemblingBytes_ += msg->shapeData.size();
            ++cursorAssemblingGot_;
            if (cursorAssemblingGot_ >= cursorAssemblingTotal_) {
                counters_.cursorMailbox.publishCustomRgba(
                    msg->visible, msg->x, msg->y, cursorAssemblingGen_, cursorAssemblingW_,
                    cursorAssemblingH_, cursorAssemblingHotX_, cursorAssemblingHotY_,
                    cursorAssemblingRgba_.data(), cursorAssemblingBytes_);
            }
        }
    } else {
        counters_.cursorMailbox.publishPositionOnly(msg->visible, msg->x, msg->y);
    }
}

void LaneReceiver::updateLossCounter() noexcept {
    if (!window_.any()) { return; }
    const std::size_t oldest = (bucket_ + 1U) % kBuckets;
    const std::uint64_t basePkt = bucketHighest_[oldest];
    const std::uint64_t baseRec = bucketReceivedSnap_[oldest];
    const std::uint64_t high = window_.highest();
    const std::uint64_t expected = high >= basePkt ? (high - basePkt) : 0ULL;
    if (expected == 0ULL) {
        counters_.lossPerMillion.store(0, kRelaxed);
        return;
    }
    const std::uint64_t got = totalReceived_ >= baseRec ? (totalReceived_ - baseRec) : 0ULL;
    const std::uint64_t lost = expected > got ? (expected - got) : 0ULL;
    const std::uint64_t ppm =
        std::min<std::uint64_t>((lost * 1'000'000ULL) / expected, 1'000'000ULL);
    counters_.lossPerMillion.store(static_cast<std::int32_t>(ppm), kRelaxed);
}

void LaneReceiver::takeFromDecoder() noexcept {
    std::uint8_t slot = 0U;
    while (decoder_.givenBack.tryPop(slot)) { frames_.giveBack(slot); }
    DecodedFrame decoded;
    bool hasLeft = false;
    while (decoder_.decoded.tryPop(decoded)) {
        noteDecoded(decoded);
        hasLeft = true;
    }
    const bool wasBehind = behind_;
    behind_ = decoder_.behind.load(std::memory_order_acquire);
    decode10us_ = decoder_.decode10us.load(std::memory_order_acquire);
    counters_.behind.store(behind_, kRelaxed);
    counters_.decode10us.store(decode10us_, kRelaxed);
    if (behind_ != wasBehind || (behind_ && hasLeft)) { reportNow_ = true; }
    const std::uint32_t life = decoder_.life.load(std::memory_order_acquire);
    if (life == frames_.life()) { return; }
    const bool wasHolding = !frames_.needsKeyframe();
    frames_.startOver(life);
    if (wasHolding) { reportNow_ = true; }
}

void LaneReceiver::noteTheDecoder() noexcept {
    const bool took = takesKeyframe_;
    takesKeyframe_ = decoder_.takesKeyframe.load(std::memory_order_acquire);
    if (takesKeyframe_ && !took && wantsKeyframe()) { reportNow_ = true; }
}

bool LaneReceiver::wantsKeyframe() const noexcept {
    return hasPicture_ && takesKeyframe_ && frames_.needsKeyframe();
}

bool LaneReceiver::mayReportGaps() const noexcept {
    return takesKeyframe_ || !frames_.needsKeyframe();
}

void LaneReceiver::noteDecoded(const DecodedFrame& decoded) noexcept {
    if (isNewer32(decoded.frame, ackFrame_)) {
        const std::uint32_t step = decoded.frame - ackFrame_;
        ackMask_ = step < kAckMaskBits ? (ackMask_ << step) : 0U;
        if (ackFrame_ != 0U && step <= kAckMaskBits) { ackMask_ |= 1U << (step - 1U); }
        ackFrame_ = decoded.frame;
    }
    if (!decoded.shown) {
        counters_.framesDropped.fetch_add(1U, kRelaxed);
        return;
    }
    counters_.framesShown.fetch_add(1U, kRelaxed);
    ++bucketShown_[bucket_];
    const FrameRecord* record = frames_.recordOf(decoded.frame);
    if (record == nullptr || decoded.atUs < record->completeUs) { return; }
    pipelineUs_ = saturate16(decoded.atUs - record->completeUs);
    counters_.pipelineUs.store(pipelineUs_, kRelaxed);
    if (!offset_.isKnown()) { return; }
    const std::uint32_t latency = offset_.onHost(decoded.atUs) - record->captureUs;
    const bool isNegative = latency >= 0x80000000U;
    counters_.latencyUs.store(isNegative ? 0U : latency, kRelaxed);
}

void LaneReceiver::settle(std::uint64_t nowUs) noexcept {
    rollBuckets(nowUs);
    takeFromDecoder();
    noteTheDecoder();
    counters_.framesLost.store(frames_.lost(), kRelaxed);
    counters_.framesRepaired.store(frames_.repaired(), kRelaxed);
    if (ended_) { return; }
    if (frames_.advanceLate(nowUs) && mayReportGaps()) { reportNow_ = true; }
    if (nowUs >= nextPingUs_) { sendPing(nowUs); }
    if (window_.any() && (reportNow_ || nowUs >= nextReportUs_)) { sendReport(nowUs); }
}

std::uint64_t LaneReceiver::deadlineUs() const noexcept {
    if (ended_) { return UINT64_MAX; }
    std::uint64_t next = std::min(nextPingUs_, frames_.nextLateUs());
    if (window_.any()) { next = std::min({next, nextReportUs_, nextBucketUs_}); }
    return next;
}

void LaneReceiver::rollBuckets(std::uint64_t nowUs) noexcept {
    if (nowUs < nextBucketUs_) { return; }
    std::uint64_t total = 0U;
    for (const std::uint64_t bytes : bucketBytes_) { total += bytes; }
    counters_.bitsPerSecond.store(total * kBitsPerByte, kRelaxed);
    std::uint64_t shown = 0U;
    for (const std::uint64_t pictures : bucketShown_) { shown += pictures; }
    counters_.shownPerSecond.store(shown, kRelaxed);
    updateLossCounter();
    for (std::size_t rolled = 0; nowUs >= nextBucketUs_; ++rolled) {
        if (rolled == kBuckets) {
            nextBucketUs_ = nowUs + kBucketUs;
            return;
        }
        bucket_ = (bucket_ + 1U) % kBuckets;
        bucketBytes_[bucket_] = 0U;
        bucketShown_[bucket_] = 0U;
        bucketHighest_[bucket_] = window_.highest();
        bucketReceivedSnap_[bucket_] = totalReceived_;
        nextBucketUs_ += kBucketUs;
    }
}

void LaneReceiver::sendPing(std::uint64_t nowUs) noexcept {
    nextPingUs_ = nowUs + (window_.any() ? kPingUs : kOpeningPingUs);
    const std::size_t written = encodePing(PingMessage{nextPing_, nowUs}, inner_);
    if (written != 0U) { send(inner_.data(), written); }
    ++nextPing_;
}

void LaneReceiver::fillTimings(ReportMessage& report) const noexcept {
    for (std::size_t back = 0; back < kReportMaxTimings; ++back) {
        const FrameRecord* record = frames_.recent(back);
        if (record == nullptr) { return; }
        report.timing[report.timingCount++] = FrameTiming{
            record->frame, low32(record->firstArrivalUs),
            saturate16(record->completeUs - record->firstArrivalUs), saturate16(record->packets)};
    }
}

void LaneReceiver::sendReport(std::uint64_t nowUs) noexcept {
    ReportMessage report;
    report.needKeyframe = wantsKeyframe();
    report.behind = behind_;
    report.ackFrame = ackFrame_;
    report.ackMask = ackMask_;
    report.highestFrame = frames_.highestFrame();
    report.highestPacket = low32(window_.highest());
    report.receivedPackets = received_;
    report.echoSendTimeUs = echoSendTimeUs_;
    if (hasEcho_) {
        report.echoArrivalUs = low32(echoAcceptedUs_);
        report.holdUs =
            nowUs >= echoAcceptedUs_ ? saturate16(nowUs - echoAcceptedUs_) : std::uint16_t{0U};
    } else {
        report.echoArrivalUs = 0U;
        report.holdUs = kReportFieldSaturated;
    }
    report.maxLossRun =
        saturate16(window_.longestGapSince(bucketHighest_[(bucket_ + 1U) % kBuckets]));
    report.pipelineUs = pipelineUs_;
    report.decode10us = decode10us_;
    fillTimings(report);
    Gap gap;
    if (mayReportGaps() && frames_.oldestGap(gap)) {
        report.gap = true;
        report.gapFrame = gap.frame;
        report.neededCount = gap.neededCount;
        report.needed = gap.needed;
    }
    reportNow_ = false;
    lastReportUs_ = nowUs;
    nextReportUs_ = nowUs + kReportFloorUs;
    completedAtReport_ = frames_.completed();
    const std::size_t written = encodeReport(report, inner_);
    if (written != 0U) { send(inner_.data(), written); }
}

void LaneReceiver::send(const std::uint8_t* inner, std::size_t len) noexcept {
    const std::size_t sealed = up_.seal(nextPacket_, inner, len, outgoing_.data());
    ++nextPacket_;
    if (port_.send != nullptr) { port_.send(port_.context, outgoing_.data(), sealed); }
}

} // namespace dish::screen
