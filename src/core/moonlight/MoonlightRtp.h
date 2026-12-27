// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room LGPL-3.0 Moonlight / GameStream RTP video & audio depacketizer,
// GF(2^8) Reed-Solomon FEC reconstructor (reusing Dish's SIMD Gf256 /
// ShardRebuild), and optional AES-128-GCM / AES-128-CBC media decryptor.
// Zero heap allocations on steady-state packet arrival.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dish::moonrtp {

inline constexpr std::size_t kRtpHeaderBytes = 12U;
inline constexpr std::size_t kNvVideoReservedBytes = 4U;
inline constexpr std::size_t kNvVideoHeaderBytes = 16U;
inline constexpr std::size_t kFrameHeaderBytes = 8U;
inline constexpr std::size_t kMaxFecBlocksPerFrame = 4U;
inline constexpr std::size_t kMaxShardsPerBlock = 255U;
inline constexpr std::size_t kMaxShardPayloadBytes = 1440U;

// Video flags in NV_VIDEO_PACKET::flags.
inline constexpr std::uint8_t kVideoFlagContainsPicData = 0x01U;
inline constexpr std::uint8_t kVideoFlagEndOfFrame = 0x02U;
inline constexpr std::uint8_t kVideoFlagStartOfFrame = 0x04U;

// Audio RS(6,4): 4 data packets + 2 parity packets per FEC block.
inline constexpr std::size_t kAudioFecDataShards = 4U;
inline constexpr std::size_t kAudioFecParityShards = 2U;
inline constexpr std::size_t kAudioFecTotalShards = kAudioFecDataShards + kAudioFecParityShards;
inline constexpr std::uint8_t kAudioRtpPayloadOpus = 97U;
inline constexpr std::uint8_t kAudioRtpPayloadFec = 127U;

struct RtpHeader {
    std::uint8_t version = 2U;
    bool marker = false;
    std::uint8_t payloadType = 0U;
    std::uint16_t sequence = 0U;
    std::uint32_t timestamp = 0U;
    std::uint32_t ssrc = 0U;
};

struct NvVideoPacketHeader {
    std::uint32_t streamPacketIndex = 0U;
    std::uint32_t frameIndex = 0U;
    std::uint8_t flags = 0U;
    std::uint8_t multiFecFlags = 0U;
    std::uint8_t multiFecBlocks = 0U; // bits 4..5: blockIndex, bits 6..7: lastBlockIndex
    std::uint32_t fecInfo = 0U;       // (shardIdx << 12) | (dataShards << 22) | (fecPct << 4)

    std::uint16_t shardIndex() const noexcept {
        return static_cast<std::uint16_t>((fecInfo >> 12U) & 0x3FFU);
    }
    std::uint16_t dataShards() const noexcept {
        return static_cast<std::uint16_t>((fecInfo >> 22U) & 0x3FFU);
    }
    std::uint8_t fecPercentage() const noexcept {
        return static_cast<std::uint8_t>((fecInfo >> 4U) & 0xFFU);
    }
    std::uint8_t blockIndex() const noexcept {
        return static_cast<std::uint8_t>((static_cast<unsigned>(multiFecBlocks) >> 4U) & 0x03U);
    }
    std::uint8_t blockCount() const noexcept {
        return static_cast<std::uint8_t>(((static_cast<unsigned>(multiFecBlocks) >> 6U) & 0x03U) +
                                         1U);
    }
};

struct VideoFrameFecReport {
    std::uint32_t frameIndex = 0U;
    std::uint16_t highestRcvdSeq = 0U;
    std::uint16_t nextContiguousSeq = 0U;
    std::uint16_t missingBeforeHighest = 0U;
    std::uint16_t totalData = 0U;
    std::uint16_t totalParity = 0U;
    std::uint16_t receivedData = 0U;
    std::uint16_t receivedParity = 0U;
    std::uint8_t fecPct = 0U;
    std::uint8_t blockIndex = 0U;
    std::uint8_t blockCount = 1U;
    bool recoveredWithFec = false;
    bool unrecoverableGap = false;
};

std::optional<RtpHeader> parseRtpHeader(const std::uint8_t* data, std::size_t len) noexcept;
std::optional<NvVideoPacketHeader> parseNvVideoHeader(const std::uint8_t* data,
                                                      std::size_t len) noexcept;

// Clean-room AES-128-CBC audio & AES-128-GCM video cipher using persistent
// EVP_CIPHER_CTX (allocated once at init, zero allocs per packet).
class MediaStreamCipher {
  public:
    MediaStreamCipher();
    ~MediaStreamCipher();
    MediaStreamCipher(const MediaStreamCipher&) = delete;
    MediaStreamCipher& operator=(const MediaStreamCipher&) = delete;

    void setKey(const std::array<std::uint8_t, 16>& rikey, std::uint32_t rikeyId) noexcept;

    // Decrypts AES-128-CBC audio payload in-place or into dst; returns plaintext length.
    std::optional<std::size_t> decryptAudioCbc(std::uint16_t rtpSeq, const std::uint8_t* src,
                                               std::size_t srcLen, std::uint8_t* dst,
                                               std::size_t dstCap) noexcept;

    // Decrypts AES-128-GCM video payload (16B tag appended) into dst; returns plaintext length.
    std::optional<std::size_t> decryptVideoGcm(std::uint32_t packetSeq, const std::uint8_t* src,
                                               std::size_t srcLen, std::uint8_t* dst,
                                               std::size_t dstCap) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Reassembles Moonlight RTP video packets with multi-block GF(2^8) Reed-Solomon
// FEC into contiguous Annex-B / AV1 access units with zero steady-state allocs.
class VideoReassembler {
  public:
    struct FrameReady {
        std::uint32_t frameIndex = 0U;
        const std::uint8_t* data = nullptr;
        std::size_t size = 0U;
        bool keyframe = false;
        VideoFrameFecReport fec{};
    };

    explicit VideoReassembler(std::size_t maxFrameBytes = std::size_t{2U} * 1024U * 1024U);

    void reset() noexcept;
    void setVideoEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                            std::uint32_t rikeyId) noexcept;

    // Feeds one UDP datagram from port 47998. Invokes `onFrame` synchronously
    // when a complete frame is assembled (with zero extra copies) and optionally
    // `onGap` if an earlier frame had to be abandoned unrecoverably.
    void pushDatagram(const std::uint8_t* data, std::size_t len,
                      const std::function<void(const FrameReady&)>& onFrame,
                      const std::function<void(std::uint32_t lostFrame)>& onGap = {}) noexcept;

  private:
    struct FecBlock {
        bool active = false;
        std::uint16_t dataShards = 0U;
        std::uint16_t parityShards = 0U;
        std::uint16_t shardPayloadLen = 0U;
        std::uint16_t receivedData = 0U;
        std::uint16_t receivedParity = 0U;
        std::uint8_t fecPct = 0U;
        std::array<bool, kMaxShardsPerBlock> present{};
        std::array<std::uint16_t, kMaxShardsPerBlock> lengths{};
        std::vector<std::uint8_t> storage; // kMaxShardsPerBlock * kMaxShardPayloadBytes

        void reset() noexcept;
        bool complete() const noexcept {
            return active && dataShards > 0U && (receivedData + receivedParity) >= dataShards;
        }
        bool reconstructIfNeeded() noexcept;
    };

    void beginFrame(std::uint32_t frameIndex, std::uint8_t blockCount) noexcept;
    bool tryEmitCurrentFrame(const std::function<void(const FrameReady&)>& onFrame) noexcept;

    bool hasFrame_ = false;
    std::uint32_t currentFrameIndex_ = 0U;
    std::uint8_t expectedBlocks_ = 1U;
    std::uint16_t highestSeq_ = 0U;
    std::uint16_t firstSeq_ = 0U;
    bool hasSeq_ = false;
    bool videoEncrypted_ = false;
    MediaStreamCipher cipher_;
    std::array<FecBlock, kMaxFecBlocksPerFrame> blocks_{};
    std::vector<std::uint8_t> assembled_;
    std::array<std::uint8_t, 2048U> decryptScratch_{};
};

// Reassembles Moonlight RTP audio packets (port 48000) with RS(6,4) GF(2^8)
// recovery and optional AES-128-CBC decryption. Zero steady-state allocs.
class AudioReassembler {
  public:
    AudioReassembler();

    void reset() noexcept;
    void setAudioEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                            std::uint32_t rikeyId) noexcept;

    // Feeds one UDP datagram from port 48000. Calls `onOpusPacket(seq, opus, len)`
    // in sequence order for each recovered 5 ms Opus frame.
    void pushDatagram(const std::uint8_t* data, std::size_t len,
                      const std::function<void(std::uint16_t seq, const std::uint8_t* opus,
                                               std::size_t opusLen)>& onOpusPacket) noexcept;

  private:
    static constexpr std::size_t kMaxAudioPayload = 512U;

    void flushBlock(const std::function<void(std::uint16_t seq, const std::uint8_t* opus,
                                             std::size_t opusLen)>& onOpusPacket) noexcept;
    void emitDataShard(std::size_t shardIdx,
                       const std::function<void(std::uint16_t seq, const std::uint8_t* opus,
                                                std::size_t opusLen)>& onOpusPacket) noexcept;

    bool audioEncrypted_ = false;
    MediaStreamCipher cipher_;
    bool hasBlock_ = false;
    std::uint16_t blockBaseSeq_ = 0U;
    std::array<bool, kAudioFecTotalShards> present_{};
    std::array<bool, kAudioFecDataShards> emitted_{};
    std::array<std::uint16_t, kAudioFecTotalShards> lengths_{};
    std::array<std::array<std::uint8_t, kMaxAudioPayload>, kAudioFecTotalShards> shards_{};
    std::array<std::uint8_t, kMaxAudioPayload> decryptScratch_{};
};

} // namespace dish::moonrtp
