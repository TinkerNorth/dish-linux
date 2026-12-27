// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room LGPL-3.0 Moonlight / GameStream / Sunshine / Apollo / Vibepollo /
// Wolf RTP video (UDP 47998) and audio (UDP 48000) reassemblers & FEC recovery.
//
// Built from public protocol specifications and Dish's own GF(2^8) SIMD kernel
// (poly 0x11D, systematic Vandermonde Reed-Solomon):
//   - Video: 12B RTP header + 4B reserved + 16B NV_VIDEO_PACKET header +
//            8B frame header on shard 0 + Annex-B / AV1 payload shards +
//            multi-block GF(2^8) systematic Vandermonde RS FEC + optional
//            AES-128-GCM video packet decryption.
//   - Audio: 12B RTP header + 5 ms Opus (2.0/5.1/7.1) data shards (4 per block)
//            + 2 RS(6,4) parity shards + optional AES-128-CBC decryption.
//   - Zero steady-state heap allocations, zero locks, zero stack bloat.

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

inline constexpr std::uint8_t kVideoRtpPayloadType = 0x00U;
inline constexpr std::uint8_t kAudioRtpPayloadOpus = 0x61U; // 97
inline constexpr std::uint8_t kAudioRtpPayloadFec = 0x7FU;  // 127

inline constexpr std::uint8_t kNvFlagContainsPicData = 0x01U;
inline constexpr std::uint8_t kNvFlagEof = 0x02U;
inline constexpr std::uint8_t kNvFlagSof = 0x04U;

inline constexpr std::size_t kMaxShardsPerBlock = 255U;
inline constexpr std::size_t kMaxFecBlocksPerFrame = 4U;
inline constexpr std::size_t kMaxShardPayloadBytes = 1440U;

inline constexpr std::size_t kAudioFecDataShards = 4U;
inline constexpr std::size_t kAudioFecParityShards = 2U;
inline constexpr std::size_t kAudioFecTotalShards = kAudioFecDataShards + kAudioFecParityShards;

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

// Clean-room GF(2^8) (poly 0x11D) systematic Vandermonde Reed-Solomon parity
// encoder matching GameStream/Sunshine/Apollo/Wolf wire parity shards.
// Computes parity shard `parityIndex` (0 <= parityIndex < totalShards - dataShards)
// into `outParity` (size `shardLen`) from `dataShards` contiguous input rows of
// stride `stride`. Exposed for clean-room unit testing and verification.
bool encodeVandermondeParityShard(std::uint16_t dataShards, std::uint16_t totalShards,
                                  std::uint16_t parityIndex, const std::uint8_t* dataStorage,
                                  std::size_t stride, std::size_t shardLen,
                                  std::uint8_t* outParity) noexcept;

// Clean-room AES-128-CBC audio & AES-128-GCM video cipher using pre-bound
// EVP_CIPHER_CTX (cipher, IV length, and key schedule bound once in setKey()
// so per-packet decryption performs zero OpenSSL heap allocs and zero key
// re-expansions).
class MediaStreamCipher {
  public:
    MediaStreamCipher();
    ~MediaStreamCipher();
    MediaStreamCipher(const MediaStreamCipher&) = delete;
    MediaStreamCipher& operator=(const MediaStreamCipher&) = delete;

    void setKey(const std::array<std::uint8_t, 16>& rikey, std::uint32_t rikeyId) noexcept;

    // Decrypts AES-128-CBC audio payload into dst; returns plaintext length.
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

// Pre-allocated Reed-Solomon scratch workspace (zero stack bloat, zero
// steady-state allocations, caches systematic Vandermonde generator matrix
// across frames with matching (k, n)).
class RsWorkspace {
  public:
    explicit RsWorkspace(std::size_t maxShards = kMaxShardsPerBlock);

    bool rebuild(std::uint16_t dataShards, std::uint16_t totalShards, std::uint16_t shardLen,
                 const bool* present, std::uint8_t* storage, std::size_t stride) noexcept;

    bool ensureSystematicParity(std::uint16_t dataShards, std::uint16_t totalShards) noexcept;

    const std::uint8_t* parityRow(std::uint16_t parityIndex) const noexcept {
        return parityMat_.data() + (static_cast<std::size_t>(parityIndex) * cachedK_);
    }

  private:
    std::size_t maxShards_ = 0U;
    std::uint16_t cachedK_ = 0U;
    std::uint16_t cachedN_ = 0U;
    std::vector<std::uint8_t> parityMat_; // (n - k) * k cached systematic parity rows
    std::vector<std::uint8_t> mat_;       // k * k working matrix
    std::vector<std::uint8_t> inv_;       // k * k inverse matrix
    std::vector<std::uint8_t> vdmTop_;    // k * k top Vandermonde submatrix
    std::vector<std::uint8_t> vdmInv_;    // k * k inverse of top Vandermonde submatrix
    std::vector<std::uint8_t> haveIndices_;
    std::vector<const std::uint8_t*> havePtrs_;
};

// Reassembles Moonlight RTP video packets with multi-block GF(2^8) systematic
// Vandermonde Reed-Solomon FEC into contiguous Annex-B / AV1 access units with
// zero steady-state allocations and optional zero-copy destination assembly.
class VideoReassembler {
  public:
    struct FrameReady {
        std::uint32_t frameIndex = 0U;
        const std::uint8_t* data = nullptr;
        std::size_t size = 0U;
        bool keyframe = false;
        VideoFrameFecReport fec{};
    };

    // Zero-overhead function-pointer callback table for hot-path receivers.
    // When `acquireDst` is non-null, shards assemble directly into the caller's
    // destination slot buffer (eliminating the intermediate assembled_ copy).
    struct Callbacks {
        void* ctx = nullptr;
        std::uint8_t* (*acquireDst)(void* ctx, std::size_t requiredBytes,
                                    std::size_t& outCap) noexcept = nullptr;
        void (*onFrame)(void* ctx, const FrameReady& frame) noexcept = nullptr;
        void (*onGap)(void* ctx, std::uint32_t lostFrame) noexcept = nullptr;
    };

    explicit VideoReassembler(std::size_t maxFrameBytes = std::size_t{2U} * 1024U * 1024U);

    void reset() noexcept;
    void setVideoEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                            std::uint32_t rikeyId) noexcept;

    // Hot-path zero-alloc entry point (no std::function).
    void pushDatagram(const std::uint8_t* data, std::size_t len, const Callbacks& cbs) noexcept;

    // Convenience overload for tests and simple callers.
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
        bool reconstructIfNeeded(RsWorkspace& rs) noexcept;
    };

    void beginFrame(std::uint32_t frameIndex, std::uint8_t blockCount) noexcept;
    bool tryEmitCurrentFrame(const Callbacks& cbs) noexcept;

    bool hasFrame_ = false;
    std::uint32_t currentFrameIndex_ = 0U;
    std::uint8_t expectedBlocks_ = 1U;
    std::uint16_t firstSeq_ = 0U;
    std::uint16_t highestSeq_ = 0U;
    bool hasSeq_ = false;

    std::array<FecBlock, kMaxFecBlocksPerFrame> blocks_{};
    RsWorkspace rs_;
    std::vector<std::uint8_t> assembled_;
    std::array<std::uint8_t, kMaxShardPayloadBytes + 64U> decryptScratch_{};
    bool videoEncrypted_ = false;
    MediaStreamCipher cipher_;
};

// Reassembles Moonlight RTP audio (UDP 48000): 4 data Opus shards + 2 RS(6,4)
// parity shards per block, with contiguous in-order emission and optional
// AES-128-CBC decryption. Zero steady-state allocations.
class AudioReassembler {
  public:
    struct Callbacks {
        void* ctx = nullptr;
        void (*onOpus)(void* ctx, std::uint16_t seq, const std::uint8_t* opus,
                       std::size_t opusLen) noexcept = nullptr;
    };

    AudioReassembler();

    void reset() noexcept;
    void setAudioEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                            std::uint32_t rikeyId) noexcept;

    // Hot-path zero-alloc entry point (no std::function).
    void pushDatagram(const std::uint8_t* data, std::size_t len, const Callbacks& cbs) noexcept;

    // Convenience overload for tests.
    void pushDatagram(const std::uint8_t* data, std::size_t len,
                      const std::function<void(std::uint16_t seq, const std::uint8_t* opus,
                                               std::size_t opusLen)>& onOpusPacket) noexcept;

  private:
    static constexpr std::size_t kMaxAudioPayload = 512U;

    void emitDataShard(std::size_t shardIdx, const Callbacks& cbs) noexcept;
    void flushBlock(const Callbacks& cbs) noexcept;

    bool hasBlock_ = false;
    std::uint16_t blockBaseSeq_ = 0U;
    std::size_t nextEmit_ = 0U;
    std::array<bool, kAudioFecTotalShards> present_{};
    std::array<bool, kAudioFecTotalShards> emitted_{};
    std::array<std::uint16_t, kAudioFecTotalShards> lengths_{};
    std::array<std::array<std::uint8_t, kMaxAudioPayload>, kAudioFecTotalShards> shards_{};
    std::array<std::uint8_t, kMaxAudioPayload + 32U> decryptScratch_{};
    RsWorkspace rs_;
    bool audioEncrypted_ = false;
    MediaStreamCipher cipher_;
};

} // namespace dish::moonrtp
