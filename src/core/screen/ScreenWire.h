// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 sealed media lane wire codecs (satellite/docs/contract.md,
// "The media lane"), including the 40-byte M7 REPORT carrying echoArrivalUs and
// decode10us. Zero heap allocations.

#pragma once

#include "core/Bits.h"
#include "core/screen/ShardPlan.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace dish::screen {

inline constexpr std::size_t kMediaClearHeaderBytes = 12;
inline constexpr std::size_t kMediaTagBytes = 16;
inline constexpr std::size_t kMediaOverheadBytes = kMediaClearHeaderBytes + kMediaTagBytes;
inline constexpr std::size_t kMediaDatagramMaxBytes = 1472;
inline constexpr std::size_t kMediaDatagramStartBytes = 1200;
inline constexpr std::size_t kMediaInnerMaxBytes = kMediaDatagramMaxBytes - kMediaOverheadBytes;
inline constexpr std::size_t kMediaMinDatagramBytes = kMediaOverheadBytes + 1;

inline constexpr std::size_t kVideoHeaderBytes = 32;
inline constexpr std::size_t kAudioHeaderBytes = 16;
inline constexpr std::size_t kMaxSoundPacketBytes = kMediaInnerMaxBytes - kAudioHeaderBytes;
inline constexpr std::size_t kProbeTokenBytes = 8;
inline constexpr std::size_t kProbeMinBytes = 4 + kProbeTokenBytes;
inline constexpr std::size_t kPongBytes = 32;
inline constexpr std::size_t kIdleBytes = 12;
inline constexpr std::size_t kEndBytes = 4;
inline constexpr std::size_t kCursorHeaderBytes = 12;
inline constexpr std::size_t kCursorShapeHeaderBytes = 6;
inline constexpr std::size_t kPingBytes = 16;
inline constexpr std::size_t kProbeAckBytes = 6 + kProbeTokenBytes;
inline constexpr std::size_t kReportFixedBytes = 40;
inline constexpr std::size_t kReportTimingBytes = 12;
inline constexpr std::size_t kReportGapBytes = 4;
inline constexpr std::size_t kReportMaxTimings = 4;
inline constexpr std::size_t kReportMaxNeeded = kMaxBlocks;
inline constexpr std::size_t kReportMaxBytes = kReportFixedBytes +
                                               (kReportMaxTimings * kReportTimingBytes) +
                                               kReportGapBytes + kReportMaxNeeded;

static_assert(kMediaOverheadBytes + kVideoHeaderBytes + kShardLimitStart ==
              kMediaDatagramStartBytes);
static_assert(kMediaOverheadBytes + kVideoHeaderBytes + kShardLimitProbed ==
              kMediaDatagramMaxBytes);

enum class MediaKind : std::uint8_t {
    Unknown = 0x00,
    Video = 0x01,
    Audio = 0x02,
    Probe = 0x03,
    Pong = 0x04,
    Idle = 0x05,
    End = 0x06,
    Cursor = 0x07,
    Ping = 0x81,
    Report = 0x82,
    ProbeAck = 0x83,
};

inline constexpr std::uint8_t kVideoFlagKeyframe = 0x01U;
inline constexpr std::uint8_t kVideoFlagRepair = 0x02U;
inline constexpr std::uint8_t kVideoFlagHdr10 = 0x04U;
inline constexpr std::uint8_t kVideoFlagChroma444 = 0x08U;
inline constexpr std::uint8_t kVideoFlagFecGf16 = 0x10U;
inline constexpr std::uint8_t kVideoFlagIntraOnly = 0x20U;
inline constexpr std::uint8_t kCursorFlagVisible = 0x01U;
inline constexpr std::uint8_t kCursorFlagHasShape = 0x02U;
inline constexpr std::uint8_t kCursorFlagStandardShape = 0x04U;
inline constexpr std::uint8_t kAudioFlagRedundant = 0x01U;
inline constexpr std::uint8_t kAudioFlagPcm16 = 0x02U;
inline constexpr std::uint8_t kAudioFlagChShift = 2U;
inline constexpr std::uint8_t kAudioFlagChMask = 0x0CU;
inline constexpr std::uint8_t kAudioFlagChLegacy = 0x00U;
inline constexpr std::uint8_t kAudioFlagCh20 = 0x04U;
inline constexpr std::uint8_t kAudioFlagCh51 = 0x08U;
inline constexpr std::uint8_t kAudioFlagCh71 = 0x0CU;

constexpr std::uint8_t audioFlagsForChannels(std::uint8_t channels) noexcept {
    if (channels == 2U) { return kAudioFlagCh20; }
    if (channels == 6U) { return kAudioFlagCh51; }
    if (channels == 8U) { return kAudioFlagCh71; }
    return kAudioFlagChLegacy;
}

constexpr std::uint8_t audioChannelsFromFlags(std::uint8_t flags,
                                              std::uint8_t fallback = 2U) noexcept {
    switch (static_cast<std::uint8_t>(flags & kAudioFlagChMask)) {
    case kAudioFlagCh20:
        return 2U;
    case kAudioFlagCh51:
        return 6U;
    case kAudioFlagCh71:
        return 8U;
    default:
        return (fallback == 6U || fallback == 8U) ? fallback : 2U;
    }
}

inline constexpr std::uint8_t kCursorStandardCustom = 0U;
inline constexpr std::uint8_t kCursorStandardArrow = 1U;
inline constexpr std::uint8_t kCursorStandardIBeam = 2U;
inline constexpr std::uint8_t kCursorStandardHand = 3U;
inline constexpr std::uint8_t kCursorStandardWait = 4U;
inline constexpr std::uint8_t kCursorStandardCrosshair = 5U;
inline constexpr std::uint8_t kCursorStandardResizeNS = 6U;
inline constexpr std::uint8_t kCursorStandardResizeEW = 7U;
inline constexpr std::uint8_t kCursorStandardResizeNESW = 8U;
inline constexpr std::uint8_t kCursorStandardResizeNWSE = 9U;
inline constexpr std::uint8_t kCursorStandardMove = 10U;
inline constexpr std::uint8_t kCursorStandardNotAllowed = 11U;
inline constexpr std::uint8_t kReportFlagGap = 0x01U;
inline constexpr std::uint8_t kReportFlagNeedKeyframe = 0x02U;
inline constexpr std::uint8_t kReportFlagBehind = 0x04U;
inline constexpr std::uint16_t kReportFieldSaturated = 0xFFFFU;
inline constexpr std::uint8_t kIdleStateUnchanged = 0U;
inline constexpr std::uint8_t kIdleStateBlocked = 1U;

enum class MediaCipher : std::uint8_t { ChaCha20Poly1305, Aes256Gcm };
const char* mediaCipherName(MediaCipher cipher) noexcept;
std::optional<MediaCipher> mediaCipherFromName(const char* name) noexcept;

// Wire END reason values. None (0) is never sent on the wire.
enum class EndReason : std::uint8_t {
    None = 0,
    AppExited = 1,
    LaunchFailed = 2,
    Closed = 3,
    Stopped = 4,
    TakenOver = 5,
    DisabledByHost = 6,
    CaptureFailed = 7,
    EncoderFailed = 8,
    ViewerLost = 9,
    SessionClosed = 10,
    Shutdown = 11,
    Restarted = 12,
    ViewerFailed = 13,
    AdminStopped = 14,
};

const char* endReasonName(EndReason reason) noexcept;
EndReason endReasonFromWire(std::uint8_t wire) noexcept;

constexpr std::uint16_t saturate16(std::uint64_t value) noexcept {
    return static_cast<std::uint16_t>(
        std::min<std::uint64_t>(value, static_cast<std::uint64_t>(kReportFieldSaturated)));
}

constexpr std::int32_t clockDiff32(std::uint32_t later, std::uint32_t earlier) noexcept {
    return bits::asInt32(later - earlier);
}

constexpr bool isNewer32(std::uint32_t a, std::uint32_t b) noexcept {
    return a != b && clockDiff32(a, b) > 0;
}

struct ClearHeader {
    std::uint32_t streamId = 0U;
    std::uint64_t packetNumber = 0U;
};

struct VideoHeader {
    std::uint8_t flags = 0U;
    std::uint16_t capture10us = 0U; // bytes 2..3 BE (0 = unmeasured/legacy)
    std::uint32_t frame = 0U;
    std::uint32_t refFrame = 0U;
    std::uint32_t frameBytes = 0U;
    std::uint16_t dataShards = 0U;
    std::uint16_t parityShards = 0U;
    std::uint16_t shard = 0U;
    std::uint16_t encode10us = 0U; // bytes 22..23 BE (0 = unmeasured/legacy)
    std::uint32_t sendTimeUs = 0U;
    std::uint32_t captureAgeUs = 0U;

    constexpr bool keyframe() const noexcept { return bits::anySet(flags, kVideoFlagKeyframe); }
    constexpr bool repair() const noexcept { return bits::anySet(flags, kVideoFlagRepair); }
    constexpr bool hdr10() const noexcept { return bits::anySet(flags, kVideoFlagHdr10); }
    constexpr bool chroma444() const noexcept { return bits::anySet(flags, kVideoFlagChroma444); }
    constexpr bool fecGf16() const noexcept { return bits::anySet(flags, kVideoFlagFecGf16); }
    constexpr bool intraOnly() const noexcept { return bits::anySet(flags, kVideoFlagIntraOnly); }
};

struct VideoMessage {
    VideoHeader header;
    ShardPlan plan;
    std::span<const std::uint8_t> shard;
};

struct AudioHeader {
    std::uint32_t seq = 0U;
    std::uint32_t sendTimeUs = 0U;
    std::uint32_t captureAgeUs = 0U;
    bool pcm16 = false;
    std::uint8_t flags = 0U;

    constexpr std::uint8_t channels(std::uint8_t fallback = 2U) const noexcept {
        return audioChannelsFromFlags(flags, fallback);
    }
};

struct AudioMessage {
    AudioHeader header;
    std::span<const std::uint8_t> primary;
    std::span<const std::uint8_t> previous; // empty unless REDUNDANT with trailing bytes
};

using ProbeToken = std::array<std::uint8_t, kProbeTokenBytes>;

struct ProbeMessage {
    std::uint16_t probeId = 0U;
    ProbeToken token{};
};

struct PongMessage {
    std::uint32_t seq = 0U;
    std::uint64_t clientTimeUs = 0U;
    std::uint64_t hostReceiveUs = 0U;
    std::uint64_t hostSendUs = 0U;
};

struct IdleMessage {
    std::uint8_t state = kIdleStateUnchanged;
    std::uint32_t newestFrame = 0U;
    std::uint32_t sendTimeUs = 0U;

    constexpr bool cannotCapture() const noexcept { return state == kIdleStateBlocked; }
};

struct EndMessage {
    std::uint8_t reason = 0U;
};

// Optional Protocol 6/7 additive 0x07 CURSOR downlink message (gated on
// viewer.cursor == true). When standardShape is true (and hasShape is false),
// byte 12 carries standardShapeId (13 B total, zero bitmap bandwidth).
struct CursorMessage {
    bool visible = false;
    bool hasShape = false;
    bool standardShape = false;
    std::uint8_t standardShapeId = kCursorStandardCustom;
    std::uint16_t shapeGen = 0U;
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint16_t hotspotX = 0U;
    std::uint16_t hotspotY = 0U;
    std::uint16_t width = 0U;
    std::uint16_t height = 0U;
    std::uint8_t chunkIdx = 0U;
    std::uint8_t chunkTotal = 0U;
    std::span<const std::uint8_t> shapeData;
};

struct PingMessage {
    std::uint32_t seq = 0U;
    std::uint64_t clientTimeUs = 0U;
};

struct ProbeAckMessage {
    std::uint16_t probeId = 0U;
    std::uint16_t datagramBytes = 0U;
    ProbeToken token{};
};

struct FrameTiming {
    std::uint32_t frame = 0U;
    std::uint32_t firstArrivalUs = 0U;
    std::uint16_t spanUs = 0U;
    std::uint16_t packets = 0U;
};

struct ReportMessage {
    bool gap = false;
    bool needKeyframe = false;
    bool behind = false;
    std::uint8_t timingCount = 0U;
    std::uint8_t neededCount = 0U;
    std::uint32_t ackFrame = 0U;
    std::uint32_t ackMask = 0U;
    std::uint32_t highestFrame = 0U;
    std::uint32_t highestPacket = 0U;
    std::uint32_t receivedPackets = 0U;
    std::uint32_t echoSendTimeUs = 0U;
    std::uint32_t echoArrivalUs = 0U;
    std::uint16_t holdUs = kReportFieldSaturated;
    std::uint16_t maxLossRun = 0U;
    std::uint16_t pipelineUs = 0U;
    std::uint16_t decode10us = 0U;
    std::array<FrameTiming, kReportMaxTimings> timing{};
    std::uint32_t gapFrame = 0U;
    std::array<std::uint8_t, kReportMaxNeeded> needed{};
};

bool encodeClearHeader(const ClearHeader& header, std::span<std::uint8_t> out) noexcept;
std::optional<ClearHeader> decodeClearHeader(std::span<const std::uint8_t> datagram) noexcept;

MediaKind mediaKindOf(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeVideoHeader(const VideoHeader& header, std::span<std::uint8_t> out) noexcept;
std::optional<VideoMessage> decodeVideo(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeAudio(const AudioHeader& header, std::span<const std::uint8_t> primary,
                        std::span<const std::uint8_t> previous,
                        std::span<std::uint8_t> out) noexcept;
std::optional<AudioMessage> decodeAudio(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeProbe(const ProbeMessage& probe, std::size_t innerBytes,
                        std::span<std::uint8_t> out) noexcept;
std::optional<ProbeMessage> decodeProbe(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodePong(const PongMessage& pong, std::span<std::uint8_t> out) noexcept;
std::optional<PongMessage> decodePong(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeIdle(const IdleMessage& idle, std::span<std::uint8_t> out) noexcept;
std::optional<IdleMessage> decodeIdle(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeEnd(const EndMessage& end, std::span<std::uint8_t> out) noexcept;
std::optional<EndMessage> decodeEnd(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeCursor(const CursorMessage& cursor, std::span<std::uint8_t> out) noexcept;
std::optional<CursorMessage> decodeCursor(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodePing(const PingMessage& ping, std::span<std::uint8_t> out) noexcept;
std::optional<PingMessage> decodePing(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeProbeAck(const ProbeAckMessage& ack, std::span<std::uint8_t> out) noexcept;
std::optional<ProbeAckMessage> decodeProbeAck(std::span<const std::uint8_t> inner) noexcept;

std::size_t encodeReport(const ReportMessage& report, std::span<std::uint8_t> out) noexcept;
std::optional<ReportMessage> decodeReport(std::span<const std::uint8_t> inner) noexcept;

} // namespace dish::screen
