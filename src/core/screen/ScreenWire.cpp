// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <cstring>

namespace dish::screen {

namespace {

constexpr std::ptrdiff_t kProbeTokenOffset = 4;
constexpr std::ptrdiff_t kProbeAckTokenOffset = 6;

bool isKind(std::span<const std::uint8_t> inner, MediaKind kind, std::size_t minBytes) noexcept {
    return inner.size() >= minBytes && inner[0] == static_cast<std::uint8_t>(kind);
}

bool beginMessage(std::span<std::uint8_t> out, MediaKind kind, std::size_t bytes) noexcept {
    if (out.size() < bytes) { return false; }
    std::fill_n(out.begin(), static_cast<std::ptrdiff_t>(bytes), std::uint8_t{0});
    out[0] = static_cast<std::uint8_t>(kind);
    return true;
}

std::size_t reportBytes(const ReportMessage& report) noexcept {
    const std::size_t gapBytes =
        report.gap ? (kReportGapBytes + static_cast<std::size_t>(report.neededCount)) : 0U;
    return kReportFixedBytes + (static_cast<std::size_t>(report.timingCount) * kReportTimingBytes) +
           gapBytes;
}

bool reportCountsValid(const ReportMessage& report) noexcept {
    return report.timingCount <= kReportMaxTimings && report.neededCount <= kReportMaxNeeded &&
           (report.gap || report.neededCount == 0U);
}

std::uint32_t shardBytesFor(const ShardPlan& plan, std::uint32_t shard) noexcept {
    if (shard < plan.dataShards) { return plan.bytesOf(shard); }
    const bool rowExists = plan.rowOf(shard) < plan.blockParityRows(plan.blockOf(shard));
    return rowExists ? plan.shardBytes : 0U;
}

} // namespace

const char* mediaCipherName(MediaCipher cipher) noexcept {
    switch (cipher) {
    case MediaCipher::ChaCha20Poly1305:
        return "chacha20poly1305";
    case MediaCipher::Aes256Gcm:
        return "aes256gcm";
    }
    return "";
}

std::optional<MediaCipher> mediaCipherFromName(const char* name) noexcept {
    if (name == nullptr) { return std::nullopt; }
    if (std::strcmp(name, "aes256gcm") == 0) { return MediaCipher::Aes256Gcm; }
    if (std::strcmp(name, "chacha20poly1305") == 0) { return MediaCipher::ChaCha20Poly1305; }
    return std::nullopt;
}

const char* endReasonName(EndReason reason) noexcept {
    switch (reason) {
    case EndReason::None:
        return "";
    case EndReason::AppExited:
        return "appExited";
    case EndReason::LaunchFailed:
        return "launchFailed";
    case EndReason::Closed:
        return "closed";
    case EndReason::Stopped:
        return "stopped";
    case EndReason::TakenOver:
        return "takenOver";
    case EndReason::DisabledByHost:
        return "disabledByHost";
    case EndReason::CaptureFailed:
        return "captureFailed";
    case EndReason::EncoderFailed:
        return "encoderFailed";
    case EndReason::ViewerLost:
        return "viewerLost";
    case EndReason::SessionClosed:
        return "sessionClosed";
    case EndReason::Shutdown:
        return "shutdown";
    case EndReason::Restarted:
        return "restarted";
    case EndReason::ViewerFailed:
        return "viewerFailed";
    case EndReason::AdminStopped:
        return "adminStopped";
    }
    return "stopped";
}

EndReason endReasonFromWire(std::uint8_t wire) noexcept {
    if (wire >= static_cast<std::uint8_t>(EndReason::AppExited) &&
        wire <= static_cast<std::uint8_t>(EndReason::AdminStopped)) {
        return static_cast<EndReason>(wire);
    }
    return EndReason::Stopped;
}

bool encodeClearHeader(const ClearHeader& header, std::span<std::uint8_t> out) noexcept {
    if (out.size() < kMediaClearHeaderBytes) { return false; }
    bits::storeBe32(out.data(), header.streamId);
    bits::storeBe64(out.data() + 4, header.packetNumber);
    return true;
}

std::optional<ClearHeader> decodeClearHeader(std::span<const std::uint8_t> datagram) noexcept {
    if (datagram.size() <= kMediaOverheadBytes || datagram.size() > kMediaDatagramMaxBytes) {
        return std::nullopt;
    }
    return ClearHeader{bits::loadBe32(datagram.data()), bits::loadBe64(datagram.data() + 4)};
}

MediaKind mediaKindOf(std::span<const std::uint8_t> inner) noexcept {
    if (inner.empty()) { return MediaKind::Unknown; }
    for (const MediaKind kind :
         {MediaKind::Video, MediaKind::Audio, MediaKind::Probe, MediaKind::Pong, MediaKind::Idle,
          MediaKind::End, MediaKind::Cursor, MediaKind::Ping, MediaKind::Report,
          MediaKind::ProbeAck}) {
        if (inner[0] == static_cast<std::uint8_t>(kind)) { return kind; }
    }
    return MediaKind::Unknown;
}

std::size_t encodeVideoHeader(const VideoHeader& header, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::Video, kVideoHeaderBytes)) { return 0U; }
    std::uint8_t* p = out.data();
    p[1] = header.flags;
    bits::storeBe16(p + 2, header.capture10us);
    bits::storeBe32(p + 4, header.frame);
    bits::storeBe32(p + 8, header.refFrame);
    bits::storeBe32(p + 12, header.frameBytes);
    bits::storeBe16(p + 16, header.dataShards);
    bits::storeBe16(p + 18, header.parityShards);
    bits::storeBe16(p + 20, header.shard);
    bits::storeBe16(p + 22, header.encode10us);
    bits::storeBe32(p + 24, header.sendTimeUs);
    bits::storeBe32(p + 28, header.captureAgeUs);
    return kVideoHeaderBytes;
}

std::optional<VideoMessage> decodeVideo(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Video, kVideoHeaderBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    VideoMessage out;
    out.header.flags = p[1];
    out.header.capture10us = bits::loadBe16(p + 2);
    out.header.frame = bits::loadBe32(p + 4);
    out.header.refFrame = bits::loadBe32(p + 8);
    out.header.frameBytes = bits::loadBe32(p + 12);
    out.header.dataShards = bits::loadBe16(p + 16);
    out.header.parityShards = bits::loadBe16(p + 18);
    out.header.shard = bits::loadBe16(p + 20);
    out.header.encode10us = bits::loadBe16(p + 22);
    out.header.sendTimeUs = bits::loadBe32(p + 24);
    out.header.captureAgeUs = bits::loadBe32(p + 28);
    out.shard = inner.subspan(kVideoHeaderBytes);
    out.plan = planFromHeader(out.header.frameBytes, out.header.dataShards);
    if (!out.plan.valid() || out.header.frame == 0U) { return std::nullopt; }
    const std::uint32_t expected = shardBytesFor(out.plan, out.header.shard);
    if (expected == 0U || out.shard.size() != expected) { return std::nullopt; }
    return out;
}

std::size_t encodeAudio(const AudioHeader& header, std::span<const std::uint8_t> primary,
                        std::span<const std::uint8_t> previous,
                        std::span<std::uint8_t> out) noexcept {
    const std::size_t bytes = kAudioHeaderBytes + primary.size() + previous.size();
    if (primary.empty() || bytes > kMediaInnerMaxBytes || out.size() < bytes) { return 0U; }
    if (!beginMessage(out, MediaKind::Audio, kAudioHeaderBytes)) { return 0U; }
    std::uint8_t* p = out.data();
    const std::uint32_t chBits = bits::u32(header.flags) & bits::u32(kAudioFlagChMask);
    p[1] = bits::lowByte((previous.empty() ? 0U : bits::u32(kAudioFlagRedundant)) |
                         (header.pcm16 ? bits::u32(kAudioFlagPcm16) : 0U) | chBits);
    bits::storeBe16(p + 2, static_cast<std::uint16_t>(primary.size()));
    bits::storeBe32(p + 4, header.seq);
    bits::storeBe32(p + 8, header.sendTimeUs);
    bits::storeBe32(p + 12, header.captureAgeUs);
    std::copy(primary.begin(), primary.end(),
              out.begin() + static_cast<std::ptrdiff_t>(kAudioHeaderBytes));
    std::copy(previous.begin(), previous.end(),
              out.begin() + static_cast<std::ptrdiff_t>(kAudioHeaderBytes + primary.size()));
    return bytes;
}

std::optional<AudioMessage> decodeAudio(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Audio, kAudioHeaderBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    const std::span<const std::uint8_t> packets = inner.subspan(kAudioHeaderBytes);
    const std::size_t primaryBytes = bits::loadBe16(p + 2);
    if (primaryBytes == 0U || primaryBytes > packets.size()) { return std::nullopt; }
    AudioMessage out;
    out.header.seq = bits::loadBe32(p + 4);
    out.header.sendTimeUs = bits::loadBe32(p + 8);
    out.header.captureAgeUs = bits::loadBe32(p + 12);
    out.header.pcm16 = bits::anySet(p[1], kAudioFlagPcm16);
    out.header.flags = p[1];
    out.primary = packets.first(primaryBytes);
    if (bits::anySet(p[1], kAudioFlagRedundant)) { out.previous = packets.subspan(primaryBytes); }
    return out;
}

std::size_t encodeProbe(const ProbeMessage& probe, std::size_t innerBytes,
                        std::span<std::uint8_t> out) noexcept {
    if (innerBytes < kProbeMinBytes || innerBytes > kMediaInnerMaxBytes) { return 0U; }
    if (!beginMessage(out, MediaKind::Probe, innerBytes)) { return 0U; }
    bits::storeBe16(out.data() + 2, probe.probeId);
    std::copy(probe.token.begin(), probe.token.end(), out.begin() + kProbeTokenOffset);
    return innerBytes;
}

std::optional<ProbeMessage> decodeProbe(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Probe, kProbeMinBytes)) { return std::nullopt; }
    ProbeMessage out;
    out.probeId = bits::loadBe16(inner.data() + 2);
    std::copy_n(inner.begin() + kProbeTokenOffset, kProbeTokenBytes, out.token.begin());
    return out;
}

std::size_t encodePong(const PongMessage& pong, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::Pong, kPongBytes)) { return 0U; }
    bits::storeBe32(out.data() + 4, pong.seq);
    bits::storeBe64(out.data() + 8, pong.clientTimeUs);
    bits::storeBe64(out.data() + 16, pong.hostReceiveUs);
    bits::storeBe64(out.data() + 24, pong.hostSendUs);
    return kPongBytes;
}

std::optional<PongMessage> decodePong(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Pong, kPongBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    return PongMessage{bits::loadBe32(p + 4), bits::loadBe64(p + 8), bits::loadBe64(p + 16),
                       bits::loadBe64(p + 24)};
}

std::size_t encodeIdle(const IdleMessage& idle, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::Idle, kIdleBytes)) { return 0U; }
    out[1] = idle.state;
    bits::storeBe32(out.data() + 4, idle.newestFrame);
    bits::storeBe32(out.data() + 8, idle.sendTimeUs);
    return kIdleBytes;
}

std::optional<IdleMessage> decodeIdle(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Idle, kIdleBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    return IdleMessage{p[1], bits::loadBe32(p + 4), bits::loadBe32(p + 8)};
}

std::size_t encodeEnd(const EndMessage& end, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::End, kEndBytes)) { return 0U; }
    out[1] = end.reason;
    return kEndBytes;
}

std::optional<EndMessage> decodeEnd(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::End, kEndBytes)) { return std::nullopt; }
    return EndMessage{inner[1]};
}

std::size_t encodeCursor(const CursorMessage& cursor, std::span<std::uint8_t> out) noexcept {
    const bool useStandard = cursor.standardShape && !cursor.hasShape;
    const std::size_t headerBytes = kCursorHeaderBytes +
                                    (cursor.hasShape ? kCursorShapeHeaderBytes : 0U) +
                                    (useStandard ? 1U : 0U);
    const std::size_t totalBytes = headerBytes + (cursor.hasShape ? cursor.shapeData.size() : 0U);
    if (totalBytes > kMediaInnerMaxBytes || !beginMessage(out, MediaKind::Cursor, totalBytes)) {
        return 0U;
    }
    std::uint8_t* p = out.data();
    p[1] = bits::lowByte((cursor.visible ? bits::u32(kCursorFlagVisible) : 0U) |
                         (cursor.hasShape ? bits::u32(kCursorFlagHasShape) : 0U) |
                         (useStandard ? bits::u32(kCursorFlagStandardShape) : 0U));
    bits::storeBe16(p + 2, cursor.shapeGen);
    bits::storeBe16(p + 4, bits::asUint16(cursor.x));
    bits::storeBe16(p + 6, bits::asUint16(cursor.y));
    bits::storeBe16(p + 8, cursor.hotspotX);
    bits::storeBe16(p + 10, cursor.hotspotY);
    if (cursor.hasShape) {
        bits::storeBe16(p + 12, cursor.width);
        bits::storeBe16(p + 14, cursor.height);
        p[16] = cursor.chunkIdx;
        p[17] = cursor.chunkTotal;
        if (!cursor.shapeData.empty()) {
            std::copy(cursor.shapeData.begin(), cursor.shapeData.end(),
                      out.begin() + static_cast<std::ptrdiff_t>(headerBytes));
        }
    } else if (useStandard) {
        p[12] = cursor.standardShapeId;
    }
    return totalBytes;
}

std::optional<CursorMessage> decodeCursor(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Cursor, kCursorHeaderBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    CursorMessage out;
    out.visible = bits::anySet(p[1], kCursorFlagVisible);
    out.hasShape = bits::anySet(p[1], kCursorFlagHasShape);
    out.standardShape = !out.hasShape && bits::anySet(p[1], kCursorFlagStandardShape);
    out.shapeGen = bits::loadBe16(p + 2);
    out.x = bits::asInt16(bits::loadBe16(p + 4));
    out.y = bits::asInt16(bits::loadBe16(p + 6));
    out.hotspotX = bits::loadBe16(p + 8);
    out.hotspotY = bits::loadBe16(p + 10);
    if (out.standardShape) {
        if (inner.size() < kCursorHeaderBytes + 1U) { return std::nullopt; }
        out.standardShapeId = p[12];
        return out;
    }
    if (!out.hasShape) { return out; }
    constexpr std::size_t kFullHeaderBytes = kCursorHeaderBytes + kCursorShapeHeaderBytes;
    if (inner.size() < kFullHeaderBytes) { return std::nullopt; }
    out.width = bits::loadBe16(p + 12);
    out.height = bits::loadBe16(p + 14);
    out.chunkIdx = p[16];
    out.chunkTotal = p[17];
    out.shapeData = inner.subspan(kFullHeaderBytes);
    return out;
}

std::size_t encodePing(const PingMessage& ping, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::Ping, kPingBytes)) { return 0U; }
    bits::storeBe32(out.data() + 4, ping.seq);
    bits::storeBe64(out.data() + 8, ping.clientTimeUs);
    return kPingBytes;
}

std::optional<PingMessage> decodePing(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Ping, kPingBytes)) { return std::nullopt; }
    return PingMessage{bits::loadBe32(inner.data() + 4), bits::loadBe64(inner.data() + 8)};
}

std::size_t encodeProbeAck(const ProbeAckMessage& ack, std::span<std::uint8_t> out) noexcept {
    if (!beginMessage(out, MediaKind::ProbeAck, kProbeAckBytes)) { return 0U; }
    bits::storeBe16(out.data() + 2, ack.probeId);
    bits::storeBe16(out.data() + 4, ack.datagramBytes);
    std::copy(ack.token.begin(), ack.token.end(), out.begin() + kProbeAckTokenOffset);
    return kProbeAckBytes;
}

std::optional<ProbeAckMessage> decodeProbeAck(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::ProbeAck, kProbeAckBytes)) { return std::nullopt; }
    ProbeAckMessage out;
    out.probeId = bits::loadBe16(inner.data() + 2);
    out.datagramBytes = bits::loadBe16(inner.data() + 4);
    std::copy_n(inner.begin() + kProbeAckTokenOffset, kProbeTokenBytes, out.token.begin());
    return out;
}

std::size_t encodeReport(const ReportMessage& report, std::span<std::uint8_t> out) noexcept {
    if (!reportCountsValid(report)) { return 0U; }
    const std::size_t bytes = reportBytes(report);
    if (!beginMessage(out, MediaKind::Report, bytes)) { return 0U; }
    std::uint8_t* p = out.data();
    p[1] = bits::lowByte((report.gap ? bits::u32(kReportFlagGap) : 0U) |
                         (report.needKeyframe ? bits::u32(kReportFlagNeedKeyframe) : 0U) |
                         (report.behind ? bits::u32(kReportFlagBehind) : 0U));
    p[2] = report.timingCount;
    p[3] = report.neededCount;
    bits::storeBe32(p + 4, report.ackFrame);
    bits::storeBe32(p + 8, report.ackMask);
    bits::storeBe32(p + 12, report.highestFrame);
    bits::storeBe32(p + 16, report.highestPacket);
    bits::storeBe32(p + 20, report.receivedPackets);
    bits::storeBe32(p + 24, report.echoSendTimeUs);
    bits::storeBe32(p + 28, report.echoArrivalUs);
    bits::storeBe16(p + 32, report.holdUs);
    bits::storeBe16(p + 34, report.maxLossRun);
    bits::storeBe16(p + 36, report.pipelineUs);
    bits::storeBe16(p + 38, report.decode10us);
    p += kReportFixedBytes;
    for (std::size_t i = 0; i < report.timingCount; ++i, p += kReportTimingBytes) {
        bits::storeBe32(p, report.timing[i].frame);
        bits::storeBe32(p + 4, report.timing[i].firstArrivalUs);
        bits::storeBe16(p + 8, report.timing[i].spanUs);
        bits::storeBe16(p + 10, report.timing[i].packets);
    }
    if (report.gap) {
        bits::storeBe32(p, report.gapFrame);
        std::copy_n(report.needed.begin(), report.neededCount, p + kReportGapBytes);
    }
    return bytes;
}

std::optional<ReportMessage> decodeReport(std::span<const std::uint8_t> inner) noexcept {
    if (!isKind(inner, MediaKind::Report, kReportFixedBytes)) { return std::nullopt; }
    const std::uint8_t* p = inner.data();
    ReportMessage out;
    out.gap = bits::anySet(p[1], kReportFlagGap);
    out.needKeyframe = bits::anySet(p[1], kReportFlagNeedKeyframe);
    out.behind = bits::anySet(p[1], kReportFlagBehind);
    out.timingCount = p[2];
    out.neededCount = p[3];
    if (!reportCountsValid(out) || inner.size() < reportBytes(out)) { return std::nullopt; }
    out.ackFrame = bits::loadBe32(p + 4);
    out.ackMask = bits::loadBe32(p + 8);
    out.highestFrame = bits::loadBe32(p + 12);
    out.highestPacket = bits::loadBe32(p + 16);
    out.receivedPackets = bits::loadBe32(p + 20);
    out.echoSendTimeUs = bits::loadBe32(p + 24);
    out.echoArrivalUs = bits::loadBe32(p + 28);
    out.holdUs = bits::loadBe16(p + 32);
    out.maxLossRun = bits::loadBe16(p + 34);
    out.pipelineUs = bits::loadBe16(p + 36);
    out.decode10us = bits::loadBe16(p + 38);
    p += kReportFixedBytes;
    for (std::size_t i = 0; i < out.timingCount; ++i, p += kReportTimingBytes) {
        out.timing[i] = FrameTiming{bits::loadBe32(p), bits::loadBe32(p + 4), bits::loadBe16(p + 8),
                                    bits::loadBe16(p + 10)};
    }
    if (out.gap) {
        out.gapFrame = bits::loadBe32(p);
        std::copy_n(p + kReportGapBytes, out.neededCount, out.needed.begin());
    }
    return out;
}

} // namespace dish::screen
