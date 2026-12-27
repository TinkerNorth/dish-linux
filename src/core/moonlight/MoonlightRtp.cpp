// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightRtp.h"

#include "Util/Endian.h"
#include "core/Bits.h"
#include "core/screen/Gf256.h"
#include "core/screen/ShardRebuild.h"

#include <openssl/evp.h>

#include <algorithm>
#include <cstring>

namespace dish::moonrtp {

namespace {

bool isFrameNewer(std::uint32_t candidate, std::uint32_t reference) noexcept {
    return static_cast<std::int32_t>(candidate - reference) > 0;
}

bool isSeqNewer16(std::uint16_t candidate, std::uint16_t reference) noexcept {
    return static_cast<std::int16_t>(candidate - reference) > 0;
}

bool detectAnnexBOrAv1Keyframe(const std::uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len < 5U) { return false; }
    const std::size_t scan = std::min<std::size_t>(len, 96U);
    for (std::size_t i = 0; i + 4U < scan; ++i) {
        std::size_t nalStart = 0U;
        if (data[i] == 0U && data[i + 1] == 0U && data[i + 2] == 1U) {
            nalStart = i + 3U;
        } else if (data[i] == 0U && data[i + 1] == 0U && data[i + 2] == 0U && data[i + 3] == 1U) {
            nalStart = i + 4U;
        } else {
            continue;
        }
        if (nalStart >= len) { break; }
        const std::uint8_t b = data[nalStart];
        // H.264 SPS (7) / IDR (5)
        const std::uint8_t h264Type = b & 0x1FU;
        if (h264Type == 5U || h264Type == 7U) { return true; }
        // HEVC VPS (32) / SPS (33) / IDR_W_RADL (19) / IDR_N_LP (20) / CRA (21)
        const auto hevcType = static_cast<std::uint8_t>((static_cast<unsigned>(b) >> 1U) & 0x3FU);
        if (hevcType == 32U || hevcType == 33U || (hevcType >= 19U && hevcType <= 21U)) {
            return true;
        }
    }
    // AV1 OBU_SEQUENCE_HEADER (type 1): byte 0 bits [6:3] == 1.
    const auto obuType = static_cast<std::uint8_t>((static_cast<unsigned>(data[0]) >> 3U) & 0x0FU);
    return obuType == 1U;
}

// Reconstructs missing data shards from a GF(2^8) Cauchy RS block using Dish's
// SIMD gf256::addScaled kernel (zero heap allocs for <= 255 shards).
bool rebuildRsBlock(std::uint16_t dataShards, std::uint16_t totalShards, std::uint16_t shardLen,
                    const bool* present, std::uint8_t* storage, std::size_t stride) noexcept {
    if (dataShards == 0U || totalShards < dataShards || totalShards > kMaxShardsPerBlock ||
        shardLen == 0U || shardLen > stride) {
        return false;
    }
    std::array<std::uint8_t, kMaxShardsPerBlock> haveIndices{};
    std::array<const std::uint8_t*, kMaxShardsPerBlock> havePtrs{};
    std::size_t haveCount = 0U;
    bool anyMissingData = false;
    for (std::uint16_t i = 0; i < dataShards; ++i) {
        if (!present[i]) { anyMissingData = true; }
    }
    if (!anyMissingData) { return true; }

    for (std::uint16_t i = 0; i < totalShards && haveCount < dataShards; ++i) {
        if (present[i]) {
            haveIndices[haveCount] = static_cast<std::uint8_t>(i);
            havePtrs[haveCount] = storage + (static_cast<std::size_t>(i) * stride);
            ++haveCount;
        }
    }
    if (haveCount < dataShards) { return false; }

    // Build surviving-row matrix and invert in-place via Gauss-Jordan over GF(2^8).
    const std::size_t k = dataShards;
    std::array<std::uint8_t, kMaxShardsPerBlock * kMaxShardsPerBlock> mat{};
    std::array<std::uint8_t, kMaxShardsPerBlock * kMaxShardsPerBlock> inv{};
    for (std::size_t r = 0; r < k; ++r) {
        inv[(r * k) + r] = 1U;
        const std::uint8_t idx = haveIndices[r];
        std::uint8_t* row = mat.data() + (r * k);
        if (idx < k) {
            row[idx] = 1U;
        } else {
            const auto parityRow = static_cast<std::uint8_t>(idx - k);
            for (std::size_t c = 0; c < k; ++c) {
                const auto x = static_cast<std::uint8_t>(k + parityRow);
                const auto y = static_cast<std::uint8_t>(c);
                row[c] = dish::screen::gf256::inverse(static_cast<std::uint8_t>(x ^ y));
            }
        }
    }

    for (std::size_t col = 0; col < k; ++col) {
        std::size_t pivot = col;
        while (pivot < k && mat[(pivot * k) + col] == 0U) { ++pivot; }
        if (pivot == k) { return false; }
        if (pivot != col) {
            for (std::size_t j = 0; j < k; ++j) {
                std::swap(mat[(col * k) + j], mat[(pivot * k) + j]);
                std::swap(inv[(col * k) + j], inv[(pivot * k) + j]);
            }
        }
        const std::uint8_t diagInv = dish::screen::gf256::inverse(mat[(col * k) + col]);
        if (diagInv != 1U) {
            for (std::size_t j = 0; j < k; ++j) {
                mat[(col * k) + j] = dish::screen::gf256::mul(mat[(col * k) + j], diagInv);
                inv[(col * k) + j] = dish::screen::gf256::mul(inv[(col * k) + j], diagInv);
            }
        }
        for (std::size_t r = 0; r < k; ++r) {
            if (r == col) { continue; }
            const std::uint8_t factor = mat[(r * k) + col];
            if (factor == 0U) { continue; }
            dish::screen::gf256::addScaled(mat.data() + (r * k), mat.data() + (col * k), factor, k);
            dish::screen::gf256::addScaled(inv.data() + (r * k), inv.data() + (col * k), factor, k);
        }
    }

    for (std::uint16_t d = 0; d < dataShards; ++d) {
        if (present[d]) { continue; }
        std::uint8_t* dst = storage + (static_cast<std::size_t>(d) * stride);
        std::memset(dst, 0, shardLen);
        const std::uint8_t* invRow = inv.data() + (static_cast<std::size_t>(d) * k);
        for (std::size_t c = 0; c < k; ++c) {
            const std::uint8_t factor = invRow[c];
            if (factor != 0U) {
                dish::screen::gf256::addScaled(dst, havePtrs[c], factor, shardLen);
            }
        }
    }
    return true;
}

} // namespace

std::optional<RtpHeader> parseRtpHeader(const std::uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len < kRtpHeaderBytes) { return std::nullopt; }
    RtpHeader h;
    h.version = static_cast<std::uint8_t>((static_cast<unsigned>(data[0]) >> 6U) & 0x03U);
    h.marker = (static_cast<unsigned>(data[1]) & 0x80U) != 0U;
    h.payloadType = static_cast<std::uint8_t>(static_cast<unsigned>(data[1]) & 0x7FU);
    h.sequence = bits::loadBe16(data + 2);
    h.timestamp = bits::loadBe32(data + 4);
    h.ssrc = bits::loadBe32(data + 8);
    return h;
}

std::optional<NvVideoPacketHeader> parseNvVideoHeader(const std::uint8_t* data,
                                                      std::size_t len) noexcept {
    if (data == nullptr || len < kNvVideoHeaderBytes) { return std::nullopt; }
    NvVideoPacketHeader h;
    h.streamPacketIndex = bits::loadLe32(data + 0);
    h.frameIndex = bits::loadLe32(data + 4);
    h.flags = data[8];
    h.multiFecFlags = data[10];
    h.multiFecBlocks = data[11];
    h.fecInfo = bits::loadLe32(data + 12);
    return h;
}

struct MediaStreamCipher::Impl {
    std::array<std::uint8_t, 16> key{};
    std::uint32_t rikeyId = 0U;
    bool hasKey = false;
    EVP_CIPHER_CTX* cbcCtx = nullptr;
    EVP_CIPHER_CTX* gcmCtx = nullptr;

    Impl() : cbcCtx(EVP_CIPHER_CTX_new()), gcmCtx(EVP_CIPHER_CTX_new()) {}
    ~Impl() {
        if (cbcCtx != nullptr) { EVP_CIPHER_CTX_free(cbcCtx); }
        if (gcmCtx != nullptr) { EVP_CIPHER_CTX_free(gcmCtx); }
    }
};

MediaStreamCipher::MediaStreamCipher() : impl_(std::make_unique<Impl>()) {}
MediaStreamCipher::~MediaStreamCipher() = default;

void MediaStreamCipher::setKey(const std::array<std::uint8_t, 16>& rikey,
                               std::uint32_t rikeyId) noexcept {
    impl_->key = rikey;
    impl_->rikeyId = rikeyId;
    impl_->hasKey = true;
}

std::optional<std::size_t> MediaStreamCipher::decryptAudioCbc(std::uint16_t rtpSeq,
                                                              const std::uint8_t* src,
                                                              std::size_t srcLen, std::uint8_t* dst,
                                                              std::size_t dstCap) noexcept {
    if (!impl_->hasKey || impl_->cbcCtx == nullptr || src == nullptr || dst == nullptr ||
        srcLen == 0U || (srcLen % 16U) != 0U || srcLen > dstCap) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 16> iv{};
    util::putU32Be(iv.data(), impl_->rikeyId + static_cast<std::uint32_t>(rtpSeq));

    if (EVP_DecryptInit_ex(impl_->cbcCtx, EVP_aes_128_cbc(), nullptr, impl_->key.data(),
                           iv.data()) != 1) {
        return std::nullopt;
    }
    int out1 = 0;
    if (EVP_DecryptUpdate(impl_->cbcCtx, dst, &out1, src, static_cast<int>(srcLen)) != 1) {
        return std::nullopt;
    }
    int out2 = 0;
    if (EVP_DecryptFinal_ex(impl_->cbcCtx, dst + out1, &out2) != 1) { return std::nullopt; }
    return static_cast<std::size_t>(out1 + out2);
}

std::optional<std::size_t> MediaStreamCipher::decryptVideoGcm(std::uint32_t packetSeq,
                                                              const std::uint8_t* src,
                                                              std::size_t srcLen, std::uint8_t* dst,
                                                              std::size_t dstCap) noexcept {
    constexpr std::size_t kTagBytes = 16U;
    if (!impl_->hasKey || impl_->gcmCtx == nullptr || src == nullptr || dst == nullptr ||
        srcLen <= kTagBytes || (srcLen - kTagBytes) > dstCap) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 12> iv{};
    bits::storeLe32(iv.data() + 0, packetSeq);
    bits::storeLe32(iv.data() + 4, impl_->rikeyId);
    iv[10] = 'V';

    const std::size_t cipherLen = srcLen - kTagBytes;
    if (EVP_DecryptInit_ex(impl_->gcmCtx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(impl_->gcmCtx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()),
                            nullptr) != 1 ||
        EVP_DecryptInit_ex(impl_->gcmCtx, nullptr, nullptr, impl_->key.data(), iv.data()) != 1) {
        return std::nullopt;
    }
    int out1 = 0;
    if (EVP_DecryptUpdate(impl_->gcmCtx, dst, &out1, src, static_cast<int>(cipherLen)) != 1) {
        return std::nullopt;
    }
    std::array<std::uint8_t, kTagBytes> tag{};
    std::memcpy(tag.data(), src + cipherLen, kTagBytes);
    if (EVP_CIPHER_CTX_ctrl(impl_->gcmCtx, EVP_CTRL_GCM_SET_TAG, static_cast<int>(kTagBytes),
                            tag.data()) != 1) {
        return std::nullopt;
    }
    int out2 = 0;
    if (EVP_DecryptFinal_ex(impl_->gcmCtx, dst + out1, &out2) != 1) { return std::nullopt; }
    return static_cast<std::size_t>(out1 + out2);
}

void VideoReassembler::FecBlock::reset() noexcept {
    active = false;
    dataShards = 0U;
    parityShards = 0U;
    shardPayloadLen = 0U;
    receivedData = 0U;
    receivedParity = 0U;
    fecPct = 0U;
    present.fill(false);
    lengths.fill(0U);
}

bool VideoReassembler::FecBlock::reconstructIfNeeded() noexcept {
    if (!complete()) { return false; }
    if (receivedData == dataShards) { return true; }
    const std::uint16_t totalShards = static_cast<std::uint16_t>(
        std::min<std::size_t>(kMaxShardsPerBlock, static_cast<std::size_t>(dataShards) +
                                                      static_cast<std::size_t>(parityShards)));
    if (!rebuildRsBlock(dataShards, totalShards, shardPayloadLen, present.data(), storage.data(),
                        kMaxShardPayloadBytes)) {
        return false;
    }
    for (std::uint16_t i = 0; i < dataShards; ++i) {
        if (!present[i]) {
            present[i] = true;
            lengths[i] = shardPayloadLen;
        }
    }
    return true;
}

VideoReassembler::VideoReassembler(std::size_t maxFrameBytes) {
    assembled_.reserve(maxFrameBytes);
    for (auto& block : blocks_) {
        block.storage.resize(kMaxShardsPerBlock * kMaxShardPayloadBytes, 0U);
    }
}

void VideoReassembler::reset() noexcept {
    hasFrame_ = false;
    currentFrameIndex_ = 0U;
    expectedBlocks_ = 1U;
    hasSeq_ = false;
    for (auto& b : blocks_) { b.reset(); }
}

void VideoReassembler::setVideoEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                                          std::uint32_t rikeyId) noexcept {
    videoEncrypted_ = enabled;
    cipher_.setKey(rikey, rikeyId);
}

void VideoReassembler::beginFrame(std::uint32_t frameIndex, std::uint8_t blockCount) noexcept {
    hasFrame_ = true;
    currentFrameIndex_ = frameIndex;
    expectedBlocks_ = std::clamp<std::uint8_t>(blockCount, 1U, kMaxFecBlocksPerFrame);
    hasSeq_ = false;
    for (auto& b : blocks_) { b.reset(); }
}

void VideoReassembler::pushDatagram(
    const std::uint8_t* data, std::size_t len,
    const std::function<void(const FrameReady&)>& onFrame,
    const std::function<void(std::uint32_t lostFrame)>& onGap) noexcept {
    constexpr std::size_t kMinVideoDatagram =
        kRtpHeaderBytes + kNvVideoReservedBytes + kNvVideoHeaderBytes;
    if (data == nullptr || len < kMinVideoDatagram) { return; }

    const auto rtp = parseRtpHeader(data, len);
    if (!rtp.has_value()) { return; }

    const std::uint8_t* payload = data + kRtpHeaderBytes + kNvVideoReservedBytes;
    std::size_t payloadLen = len - (kRtpHeaderBytes + kNvVideoReservedBytes);

    if (videoEncrypted_) {
        const auto decLen = cipher_.decryptVideoGcm(rtp->sequence, payload, payloadLen,
                                                    decryptScratch_.data(), decryptScratch_.size());
        if (!decLen.has_value() || *decLen < kNvVideoHeaderBytes) { return; }
        payload = decryptScratch_.data();
        payloadLen = *decLen;
    }

    const auto nv = parseNvVideoHeader(payload, payloadLen);
    if (!nv.has_value()) { return; }

    const std::uint8_t* shardBytes = payload + kNvVideoHeaderBytes;
    const std::size_t shardLen = payloadLen - kNvVideoHeaderBytes;
    if (shardLen == 0U || shardLen > kMaxShardPayloadBytes) { return; }

    if (!hasFrame_) {
        beginFrame(nv->frameIndex, nv->blockCount());
    } else if (nv->frameIndex != currentFrameIndex_) {
        if (!isFrameNewer(nv->frameIndex, currentFrameIndex_)) { return; }
        if (onGap) { onGap(currentFrameIndex_); }
        beginFrame(nv->frameIndex, nv->blockCount());
    }

    if (!hasSeq_) {
        firstSeq_ = rtp->sequence;
        highestSeq_ = rtp->sequence;
        hasSeq_ = true;
    } else if (isSeqNewer16(rtp->sequence, highestSeq_)) {
        highestSeq_ = rtp->sequence;
    }

    const std::uint8_t blockIdx = nv->blockIndex();
    if (blockIdx >= kMaxFecBlocksPerFrame) { return; }
    expectedBlocks_ = std::max(expectedBlocks_, nv->blockCount());

    FecBlock& block = blocks_[blockIdx];
    const std::uint16_t shardIdx = nv->shardIndex();
    const std::uint16_t dataShards = nv->dataShards();
    if (dataShards == 0U || dataShards >= kMaxShardsPerBlock || shardIdx >= kMaxShardsPerBlock) {
        return;
    }
    block.active = true;
    block.dataShards = dataShards;
    block.fecPct = nv->fecPercentage();
    const std::uint16_t computedParity = static_cast<std::uint16_t>(std::max<std::uint32_t>(
        1U, (static_cast<std::uint32_t>(dataShards) * block.fecPct + 99U) / 100U));
    block.parityShards = std::max<std::uint16_t>(
        block.parityShards, shardIdx >= dataShards
                                ? static_cast<std::uint16_t>(shardIdx - dataShards + 1U)
                                : computedParity);
    block.shardPayloadLen =
        std::max<std::uint16_t>(block.shardPayloadLen, static_cast<std::uint16_t>(shardLen));

    if (!block.present[shardIdx]) {
        std::uint8_t* dst =
            block.storage.data() + (static_cast<std::size_t>(shardIdx) * kMaxShardPayloadBytes);
        std::memcpy(dst, shardBytes, shardLen);
        if (shardLen < block.shardPayloadLen) {
            std::memset(dst + shardLen, 0, block.shardPayloadLen - shardLen);
        }
        block.lengths[shardIdx] = static_cast<std::uint16_t>(shardLen);
        block.present[shardIdx] = true;
        if (shardIdx < dataShards) {
            ++block.receivedData;
        } else {
            ++block.receivedParity;
        }
    }

    tryEmitCurrentFrame(onFrame);
}

bool VideoReassembler::tryEmitCurrentFrame(
    const std::function<void(const FrameReady&)>& onFrame) noexcept {
    for (std::uint8_t b = 0; b < expectedBlocks_; ++b) {
        if (!blocks_[b].complete()) { return false; }
    }

    bool usedFec = false;
    assembled_.clear();
    std::uint16_t totalData = 0U;
    std::uint16_t totalParity = 0U;
    std::uint16_t rcvdData = 0U;
    std::uint16_t rcvdParity = 0U;
    std::uint8_t lastFecPct = 0U;

    for (std::uint8_t b = 0; b < expectedBlocks_; ++b) {
        FecBlock& block = blocks_[b];
        if (block.receivedData < block.dataShards) {
            if (!block.reconstructIfNeeded()) { return false; }
            usedFec = true;
        }
        totalData = static_cast<std::uint16_t>(totalData + block.dataShards);
        totalParity = static_cast<std::uint16_t>(totalParity + block.parityShards);
        rcvdData = static_cast<std::uint16_t>(rcvdData + block.receivedData);
        rcvdParity = static_cast<std::uint16_t>(rcvdParity + block.receivedParity);
        lastFecPct = block.fecPct;

        for (std::uint16_t s = 0; s < block.dataShards; ++s) {
            const std::uint8_t* src =
                block.storage.data() + (static_cast<std::size_t>(s) * kMaxShardPayloadBytes);
            std::size_t copyLen = block.lengths[s];
            std::size_t skip = 0U;
            // Shard 0 of block 0 begins with the 8-byte GameStream frame header.
            if (b == 0U && s == 0U && copyLen > kFrameHeaderBytes) {
                skip = kFrameHeaderBytes;
                copyLen -= kFrameHeaderBytes;
            }
            if (assembled_.size() + copyLen > assembled_.capacity()) {
                reset();
                return false;
            }
            const std::size_t prev = assembled_.size();
            assembled_.resize(prev + copyLen);
            std::memcpy(assembled_.data() + prev, src + skip, copyLen);
        }
    }

    if (onFrame && !assembled_.empty()) {
        FrameReady ready;
        ready.frameIndex = currentFrameIndex_;
        ready.data = assembled_.data();
        ready.size = assembled_.size();
        ready.keyframe = detectAnnexBOrAv1Keyframe(ready.data, ready.size);
        ready.fec.frameIndex = currentFrameIndex_;
        ready.fec.highestRcvdSeq = highestSeq_;
        ready.fec.nextContiguousSeq = static_cast<std::uint16_t>(firstSeq_ + totalData);
        ready.fec.totalData = totalData;
        ready.fec.totalParity = totalParity;
        ready.fec.receivedData = rcvdData;
        ready.fec.receivedParity = rcvdParity;
        ready.fec.fecPct = lastFecPct;
        ready.fec.blockIndex = static_cast<std::uint8_t>(expectedBlocks_ - 1U);
        ready.fec.blockCount = expectedBlocks_;
        ready.fec.recoveredWithFec = usedFec;
        onFrame(ready);
    }

    hasFrame_ = false;
    for (auto& b : blocks_) { b.reset(); }
    return true;
}

AudioReassembler::AudioReassembler() = default;

void AudioReassembler::reset() noexcept {
    hasBlock_ = false;
    blockBaseSeq_ = 0U;
    present_.fill(false);
    emitted_.fill(false);
    lengths_.fill(0U);
}

void AudioReassembler::setAudioEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                                          std::uint32_t rikeyId) noexcept {
    audioEncrypted_ = enabled;
    cipher_.setKey(rikey, rikeyId);
}

void AudioReassembler::emitDataShard(
    std::size_t shardIdx,
    const std::function<void(std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen)>&
        onOpusPacket) noexcept {
    if (shardIdx >= kAudioFecDataShards || emitted_[shardIdx] || !present_[shardIdx]) { return; }
    emitted_[shardIdx] = true;
    const auto seq = static_cast<std::uint16_t>(blockBaseSeq_ + shardIdx);
    const std::uint8_t* src = shards_[shardIdx].data();
    std::size_t len = lengths_[shardIdx];
    if (audioEncrypted_) {
        const auto decLen =
            cipher_.decryptAudioCbc(seq, src, len, decryptScratch_.data(), decryptScratch_.size());
        if (!decLen.has_value() || *decLen == 0U) { return; }
        src = decryptScratch_.data();
        len = *decLen;
    }
    if (onOpusPacket && len > 0U) { onOpusPacket(seq, src, len); }
}

void AudioReassembler::flushBlock(
    const std::function<void(std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen)>&
        onOpusPacket) noexcept {
    if (!hasBlock_) { return; }
    std::size_t have = 0U;
    std::uint16_t maxLen = 0U;
    for (std::size_t i = 0; i < kAudioFecTotalShards; ++i) {
        if (present_[i]) {
            ++have;
            maxLen = std::max(maxLen, lengths_[i]);
        }
    }
    if (have >= kAudioFecDataShards && maxLen > 0U && maxLen <= kMaxAudioPayload) {
        if (rebuildRsBlock(kAudioFecDataShards, kAudioFecTotalShards, maxLen, present_.data(),
                           shards_[0].data(), kMaxAudioPayload)) {
            for (std::size_t i = 0; i < kAudioFecDataShards; ++i) {
                if (!present_[i]) {
                    present_[i] = true;
                    lengths_[i] = maxLen;
                }
            }
        }
    }
    for (std::size_t i = 0; i < kAudioFecDataShards; ++i) { emitDataShard(i, onOpusPacket); }
    reset();
}

void AudioReassembler::pushDatagram(
    const std::uint8_t* data, std::size_t len,
    const std::function<void(std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen)>&
        onOpusPacket) noexcept {
    if (data == nullptr || len <= kRtpHeaderBytes) { return; }
    const auto rtp = parseRtpHeader(data, len);
    if (!rtp.has_value()) { return; }

    const std::uint8_t* payload = data + kRtpHeaderBytes;
    const std::size_t payloadLen = len - kRtpHeaderBytes;

    if (rtp->payloadType == kAudioRtpPayloadFec) {
        // Audio FEC packet header: 12B FEC header (shardIdx(1), payloadType(1),
        // baseSeq(u16 BE), baseTimestamp(u32 BE), ssrc(u32 BE)) + parity bytes.
        constexpr std::size_t kAudioFecHeaderBytes = 12U;
        if (payloadLen <= kAudioFecHeaderBytes) { return; }
        const std::uint8_t fecShardIdx = payload[0];
        const std::uint16_t baseSeq = bits::loadBe16(payload + 2);
        const std::size_t parityLen = payloadLen - kAudioFecHeaderBytes;
        if (fecShardIdx >= kAudioFecParityShards || parityLen > kMaxAudioPayload) { return; }

        if (!hasBlock_) {
            hasBlock_ = true;
            blockBaseSeq_ = baseSeq;
        } else if (baseSeq != blockBaseSeq_) {
            if (!isSeqNewer16(baseSeq, blockBaseSeq_)) { return; }
            flushBlock(onOpusPacket);
            hasBlock_ = true;
            blockBaseSeq_ = baseSeq;
        }
        const std::size_t slot = kAudioFecDataShards + fecShardIdx;
        std::memcpy(shards_[slot].data(), payload + kAudioFecHeaderBytes, parityLen);
        if (parityLen < kMaxAudioPayload) {
            std::memset(shards_[slot].data() + parityLen, 0, kMaxAudioPayload - parityLen);
        }
        lengths_[slot] = static_cast<std::uint16_t>(parityLen);
        present_[slot] = true;

        std::size_t have = 0U;
        for (std::size_t i = 0; i < kAudioFecTotalShards; ++i) {
            if (present_[i]) { ++have; }
        }
        if (have >= kAudioFecDataShards) { flushBlock(onOpusPacket); }
        return;
    }

    if (payloadLen > kMaxAudioPayload) { return; }
    const auto blockBase =
        static_cast<std::uint16_t>(rtp->sequence - (rtp->sequence % kAudioFecDataShards));
    const std::size_t shardIdx = rtp->sequence % kAudioFecDataShards;

    if (!hasBlock_) {
        hasBlock_ = true;
        blockBaseSeq_ = blockBase;
    } else if (blockBase != blockBaseSeq_) {
        if (!isSeqNewer16(blockBase, blockBaseSeq_)) { return; }
        flushBlock(onOpusPacket);
        hasBlock_ = true;
        blockBaseSeq_ = blockBase;
    }

    std::memcpy(shards_[shardIdx].data(), payload, payloadLen);
    if (payloadLen < kMaxAudioPayload) {
        std::memset(shards_[shardIdx].data() + payloadLen, 0, kMaxAudioPayload - payloadLen);
    }
    lengths_[shardIdx] = static_cast<std::uint16_t>(payloadLen);
    present_[shardIdx] = true;

    // Emit contiguous in-order data packets immediately for lowest latency!
    bool contiguous = true;
    for (std::size_t i = 0; i <= shardIdx; ++i) {
        if (!present_[i]) {
            contiguous = false;
            break;
        }
    }
    if (contiguous) { emitDataShard(shardIdx, onOpusPacket); }

    bool allData = true;
    for (std::size_t i = 0; i < kAudioFecDataShards; ++i) {
        if (!present_[i]) { allData = false; }
    }
    if (allData) { reset(); }
}

} // namespace dish::moonrtp
