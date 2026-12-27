// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightRtp.h"

#include "core/Bits.h"
#include "core/screen/Gf256.h"

#include <openssl/evp.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace dish::moonrtp {

namespace {

constexpr bool isSeqNewer16(std::uint16_t a, std::uint16_t b) noexcept {
    return static_cast<std::int16_t>(a - b) > 0;
}

constexpr bool isFrameNewer(std::uint32_t a, std::uint32_t b) noexcept {
    return static_cast<std::int32_t>(a - b) > 0;
}

// Precomputed GF(2^8) generator alpha=2 power table modulo 0x11D
// (x^8 + x^4 + x^3 + x^2 + 1), used to construct systematic Vandermonde RS
// generator matrices.
constexpr std::array<std::uint8_t, 512> makeGfExpTable() noexcept {
    std::array<std::uint8_t, 512> exp{};
    std::uint32_t v = 1U;
    for (std::size_t i = 0U; i < 255U; ++i) {
        exp[i] = static_cast<std::uint8_t>(v);
        exp[i + 255U] = static_cast<std::uint8_t>(v);
        v <<= 1U;
        if ((v & 0x100U) != 0U) { v ^= dish::screen::gf256::kPrimitivePoly; }
    }
    exp[510U] = exp[0U];
    exp[511U] = exp[1U];
    return exp;
}

constexpr std::array<std::uint8_t, 512> kGfExp = makeGfExpTable();

// Evaluates row `r` (0..255), column `c` (0..k-1) of the canonical Vandermonde
// matrix over GF(2^8):
//   row 0      : evaluation at x = 0     -> [1, 0, 0, ..., 0]
//   row r >= 1 : evaluation at x = a^(r-1) -> a^((r-1) * c)
constexpr std::uint8_t vandermondeEntry(std::size_t r, std::size_t c) noexcept {
    if (r == 0U) { return c == 0U ? 1U : 0U; }
    if (c == 0U) { return 1U; }
    return kGfExp[((r - 1U) * c) % 255U];
}

// Inverts a k*k matrix over GF(2^8) in-place using Gauss-Jordan elimination
// and Dish's SIMD gf256::addScaled kernel. `mat` is destroyed; `inv` holds the
// inverse on success.
bool invertGf256Matrix(std::uint8_t* mat, std::uint8_t* inv, std::size_t k) noexcept {
    std::memset(inv, 0, k * k);
    for (std::size_t r = 0U; r < k; ++r) { inv[(r * k) + r] = 1U; }

    for (std::size_t col = 0U; col < k; ++col) {
        std::size_t pivot = col;
        while (pivot < k && mat[(pivot * k) + col] == 0U) { ++pivot; }
        if (pivot == k) { return false; }
        if (pivot != col) {
            for (std::size_t j = 0U; j < k; ++j) {
                std::swap(mat[(col * k) + j], mat[(pivot * k) + j]);
                std::swap(inv[(col * k) + j], inv[(pivot * k) + j]);
            }
        }
        const std::uint8_t diagInv = dish::screen::gf256::inverse(mat[(col * k) + col]);
        if (diagInv != 1U) {
            for (std::size_t j = 0U; j < k; ++j) {
                mat[(col * k) + j] = dish::screen::gf256::mul(mat[(col * k) + j], diagInv);
                inv[(col * k) + j] = dish::screen::gf256::mul(inv[(col * k) + j], diagInv);
            }
        }
        for (std::size_t r = 0U; r < k; ++r) {
            if (r == col) { continue; }
            const std::uint8_t factor = mat[(r * k) + col];
            if (factor == 0U) { continue; }
            dish::screen::gf256::addScaled(mat + (r * k), mat + (col * k), factor, k);
            dish::screen::gf256::addScaled(inv + (r * k), inv + (col * k), factor, k);
        }
    }
    return true;
}

// Inspects Annex-B H.264/HEVC or AV1 bitstream prefix for keyframe/IDR.
bool detectAnnexBOrAv1Keyframe(const std::uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len < 4U) { return false; }
    const std::size_t scanLimit = std::min<std::size_t>(len, 512U);
    for (std::size_t i = 0U; i + 4U < scanLimit; ++i) {
        std::size_t nalStart = 0U;
        if (data[i] == 0U && data[i + 1U] == 0U && data[i + 2U] == 1U) {
            nalStart = i + 3U;
        } else if (data[i] == 0U && data[i + 1U] == 0U && data[i + 2U] == 0U &&
                   data[i + 3U] == 1U) {
            nalStart = i + 4U;
        } else {
            continue;
        }
        if (nalStart >= len) { break; }
        const std::uint8_t b = data[nalStart];
        const std::uint8_t h264Type = b & 0x1FU;
        if (h264Type == 5U || h264Type == 7U) { return true; }
        const auto hevcType = static_cast<std::uint8_t>((static_cast<unsigned>(b) >> 1U) & 0x3FU);
        if (hevcType == 32U || hevcType == 33U || (hevcType >= 19U && hevcType <= 21U)) {
            return true;
        }
    }
    const auto obuType = static_cast<std::uint8_t>((static_cast<unsigned>(data[0]) >> 3U) & 0x0FU);
    return obuType == 1U;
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

bool encodeVandermondeParityShard(std::uint16_t dataShards, std::uint16_t totalShards,
                                  std::uint16_t parityIndex, const std::uint8_t* dataStorage,
                                  std::size_t stride, std::size_t shardLen,
                                  std::uint8_t* outParity) noexcept {
    if (dataShards == 0U || totalShards <= dataShards || totalShards > kMaxShardsPerBlock ||
        parityIndex >= static_cast<std::uint16_t>(totalShards - dataShards) ||
        dataStorage == nullptr || outParity == nullptr || shardLen == 0U || shardLen > stride) {
        return false;
    }
    RsWorkspace ws(totalShards);
    if (!ws.ensureSystematicParity(dataShards, totalShards)) { return false; }
    const std::uint8_t* row = ws.parityRow(parityIndex);
    std::memset(outParity, 0, shardLen);
    for (std::uint16_t c = 0U; c < dataShards; ++c) {
        const std::uint8_t coeff = row[c];
        if (coeff != 0U) {
            dish::screen::gf256::addScaled(
                outParity, dataStorage + (static_cast<std::size_t>(c) * stride), coeff, shardLen);
        }
    }
    return true;
}

struct MediaStreamCipher::Impl {
    std::array<std::uint8_t, 16> key{};
    std::uint32_t rikeyId = 0U;
    bool hasKey = false;
    bool cbcBound = false;
    bool gcmBound = false;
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
    impl_->cbcBound = false;
    impl_->gcmBound = false;

    // Bind cipher, IV length, and expanded AES-128 key schedule ONCE per stream
    // so steady-state per-packet decryption passes nullptr for cipher/key and
    // incurs zero OpenSSL 3 heap allocations and zero key re-expansions.
    if (impl_->cbcCtx != nullptr) {
        EVP_CIPHER_CTX_reset(impl_->cbcCtx);
        impl_->cbcBound = EVP_DecryptInit_ex(impl_->cbcCtx, EVP_aes_128_cbc(), nullptr,
                                             impl_->key.data(), nullptr) == 1;
    }
    if (impl_->gcmCtx != nullptr) {
        EVP_CIPHER_CTX_reset(impl_->gcmCtx);
        impl_->gcmBound =
            EVP_DecryptInit_ex(impl_->gcmCtx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1 &&
            EVP_CIPHER_CTX_ctrl(impl_->gcmCtx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
            EVP_DecryptInit_ex(impl_->gcmCtx, nullptr, nullptr, impl_->key.data(), nullptr) == 1;
    }
}

std::optional<std::size_t> MediaStreamCipher::decryptAudioCbc(std::uint16_t rtpSeq,
                                                              const std::uint8_t* src,
                                                              std::size_t srcLen, std::uint8_t* dst,
                                                              std::size_t dstCap) noexcept {
    if (!impl_->hasKey || !impl_->cbcBound || impl_->cbcCtx == nullptr || src == nullptr ||
        dst == nullptr || srcLen == 0U || (srcLen % 16U) != 0U || srcLen > dstCap) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 16> iv{};
    bits::storeBe32(iv.data(), impl_->rikeyId + static_cast<std::uint32_t>(rtpSeq));

    if (EVP_DecryptInit_ex(impl_->cbcCtx, nullptr, nullptr, nullptr, iv.data()) != 1) {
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
    if (!impl_->hasKey || !impl_->gcmBound || impl_->gcmCtx == nullptr || src == nullptr ||
        dst == nullptr || srcLen <= kTagBytes || (srcLen - kTagBytes) > dstCap) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 12> iv{};
    bits::storeLe32(iv.data() + 0, packetSeq);
    bits::storeLe32(iv.data() + 4, impl_->rikeyId);
    iv[10] = 'V';

    const std::size_t cipherLen = srcLen - kTagBytes;
    if (EVP_DecryptInit_ex(impl_->gcmCtx, nullptr, nullptr, nullptr, iv.data()) != 1) {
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

RsWorkspace::RsWorkspace(std::size_t maxShards) : maxShards_(maxShards) {
    const std::size_t sq = maxShards_ * maxShards_;
    parityMat_.resize(sq, 0U);
    mat_.resize(sq, 0U);
    inv_.resize(sq, 0U);
    vdmTop_.resize(sq, 0U);
    vdmInv_.resize(sq, 0U);
    haveIndices_.resize(maxShards_, 0U);
    havePtrs_.resize(maxShards_, nullptr);
}

bool RsWorkspace::ensureSystematicParity(std::uint16_t dataShards,
                                         std::uint16_t totalShards) noexcept {
    if (dataShards == 0U || totalShards < dataShards || totalShards > maxShards_) { return false; }
    if (cachedK_ == dataShards && cachedN_ == totalShards) { return true; }

    const std::size_t k = dataShards;
    const auto m = static_cast<std::size_t>(totalShards - dataShards);
    if (m == 0U) {
        cachedK_ = dataShards;
        cachedN_ = totalShards;
        return true;
    }

    // Build top k*k Vandermonde submatrix V_top and invert it.
    for (std::size_t r = 0U; r < k; ++r) {
        for (std::size_t c = 0U; c < k; ++c) { vdmTop_[(r * k) + c] = vandermondeEntry(r, c); }
    }
    if (!invertGf256Matrix(vdmTop_.data(), vdmInv_.data(), k)) { return false; }

    // Systematic parity matrix P = V_bottom * (V_top)^-1  (dimensions m * k).
    for (std::size_t p = 0U; p < m; ++p) {
        std::uint8_t* outRow = parityMat_.data() + (p * k);
        const std::size_t vRow = k + p;
        for (std::size_t c = 0U; c < k; ++c) {
            std::uint8_t acc = 0U;
            for (std::size_t t = 0U; t < k; ++t) {
                const std::uint8_t a = vandermondeEntry(vRow, t);
                const std::uint8_t b = vdmInv_[(t * k) + c];
                if (a != 0U && b != 0U) { acc ^= dish::screen::gf256::mul(a, b); }
            }
            outRow[c] = acc;
        }
    }

    cachedK_ = dataShards;
    cachedN_ = totalShards;
    return true;
}

bool RsWorkspace::rebuild(std::uint16_t dataShards, std::uint16_t totalShards,
                          std::uint16_t shardLen, const bool* present, std::uint8_t* storage,
                          std::size_t stride) noexcept {
    if (dataShards == 0U || totalShards < dataShards || totalShards > maxShards_ ||
        shardLen == 0U || shardLen > stride || present == nullptr || storage == nullptr) {
        return false;
    }
    bool anyMissingData = false;
    for (std::uint16_t i = 0U; i < dataShards; ++i) {
        if (!present[i]) { anyMissingData = true; }
    }
    if (!anyMissingData) { return true; }

    std::size_t haveCount = 0U;
    for (std::uint16_t i = 0U; i < totalShards && haveCount < dataShards; ++i) {
        if (present[i]) {
            haveIndices_[haveCount] = static_cast<std::uint8_t>(i);
            havePtrs_[haveCount] = storage + (static_cast<std::size_t>(i) * stride);
            ++haveCount;
        }
    }
    if (haveCount < dataShards) { return false; }
    if (!ensureSystematicParity(dataShards, totalShards)) { return false; }

    const std::size_t k = dataShards;
    std::memset(mat_.data(), 0, k * k);
    for (std::size_t r = 0U; r < k; ++r) {
        const std::uint8_t idx = haveIndices_[r];
        std::uint8_t* row = mat_.data() + (r * k);
        if (idx < k) {
            row[idx] = 1U;
        } else {
            const auto pIdx = static_cast<std::uint16_t>(idx - k);
            std::memcpy(row, parityRow(pIdx), k);
        }
    }

    if (!invertGf256Matrix(mat_.data(), inv_.data(), k)) { return false; }

    for (std::uint16_t d = 0U; d < dataShards; ++d) {
        if (present[d]) { continue; }
        std::uint8_t* dst = storage + (static_cast<std::size_t>(d) * stride);
        std::memset(dst, 0, shardLen);
        const std::uint8_t* invRow = inv_.data() + (static_cast<std::size_t>(d) * k);
        for (std::size_t c = 0U; c < k; ++c) {
            const std::uint8_t factor = invRow[c];
            if (factor != 0U) {
                dish::screen::gf256::addScaled(dst, havePtrs_[c], factor, shardLen);
            }
        }
    }
    return true;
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

bool VideoReassembler::FecBlock::reconstructIfNeeded(RsWorkspace& rs) noexcept {
    if (!complete()) { return false; }
    if (receivedData == dataShards) { return true; }
    const auto totalShards = static_cast<std::uint16_t>(
        std::min<std::size_t>(kMaxShardsPerBlock, static_cast<std::size_t>(dataShards) +
                                                      static_cast<std::size_t>(parityShards)));
    if (!rs.rebuild(dataShards, totalShards, shardPayloadLen, present.data(), storage.data(),
                    kMaxShardPayloadBytes)) {
        return false;
    }
    for (std::uint16_t i = 0U; i < dataShards; ++i) {
        if (!present[i]) {
            present[i] = true;
            lengths[i] = shardPayloadLen;
        }
    }
    return true;
}

VideoReassembler::VideoReassembler(std::size_t maxFrameBytes) : rs_(kMaxShardsPerBlock) {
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

void VideoReassembler::pushDatagram(const std::uint8_t* data, std::size_t len,
                                    const Callbacks& cbs) noexcept {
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
        if (cbs.onGap != nullptr) { cbs.onGap(cbs.ctx, currentFrameIndex_); }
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
    const auto computedParity = static_cast<std::uint16_t>(std::max<std::uint32_t>(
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
        // Zero the full tail [shardLen .. kMaxShardPayloadBytes) immediately so
        // an out-of-order short tail shard never leaves stale bytes from a
        // previous frame if a subsequent shard expands block.shardPayloadLen.
        if (shardLen < kMaxShardPayloadBytes) {
            std::memset(dst + shardLen, 0, kMaxShardPayloadBytes - shardLen);
        }
        block.lengths[shardIdx] = static_cast<std::uint16_t>(shardLen);
        block.present[shardIdx] = true;
        if (shardIdx < dataShards) {
            ++block.receivedData;
        } else {
            ++block.receivedParity;
        }
    }

    tryEmitCurrentFrame(cbs);
}

void VideoReassembler::pushDatagram(
    const std::uint8_t* data, std::size_t len,
    const std::function<void(const FrameReady&)>& onFrame,
    const std::function<void(std::uint32_t lostFrame)>& onGap) noexcept {
    struct FnCtx {
        const std::function<void(const FrameReady&)>* onFrame;
        const std::function<void(std::uint32_t)>* onGap;
    } fnCtx{&onFrame, &onGap};
    Callbacks cbs;
    cbs.ctx = &fnCtx;
    cbs.onFrame = [](void* raw, const FrameReady& frame) noexcept {
        const auto* c = static_cast<const FnCtx*>(raw);
        if (c->onFrame != nullptr && *c->onFrame) { (*c->onFrame)(frame); }
    };
    cbs.onGap = [](void* raw, std::uint32_t lost) noexcept {
        const auto* c = static_cast<const FnCtx*>(raw);
        if (c->onGap != nullptr && *c->onGap) { (*c->onGap)(lost); }
    };
    pushDatagram(data, len, cbs);
}

bool VideoReassembler::tryEmitCurrentFrame(const Callbacks& cbs) noexcept {
    for (std::uint8_t b = 0U; b < expectedBlocks_; ++b) {
        if (!blocks_[b].complete()) { return false; }
    }

    bool usedFec = false;
    std::uint16_t totalData = 0U;
    std::uint16_t totalParity = 0U;
    std::uint16_t rcvdData = 0U;
    std::uint16_t rcvdParity = 0U;
    std::uint8_t lastFecPct = 0U;
    std::size_t totalFrameBytes = 0U;

    for (std::uint8_t b = 0U; b < expectedBlocks_; ++b) {
        FecBlock& block = blocks_[b];
        if (block.receivedData < block.dataShards) {
            if (!block.reconstructIfNeeded(rs_)) { return false; }
            usedFec = true;
        }
        totalData = static_cast<std::uint16_t>(totalData + block.dataShards);
        totalParity = static_cast<std::uint16_t>(totalParity + block.parityShards);
        rcvdData = static_cast<std::uint16_t>(rcvdData + block.receivedData);
        rcvdParity = static_cast<std::uint16_t>(rcvdParity + block.receivedParity);
        lastFecPct = block.fecPct;

        for (std::uint16_t s = 0U; s < block.dataShards; ++s) {
            std::size_t copyLen = block.lengths[s];
            if (b == 0U && s == 0U && copyLen > kFrameHeaderBytes) { copyLen -= kFrameHeaderBytes; }
            totalFrameBytes += copyLen;
        }
    }

    if (totalFrameBytes == 0U) {
        hasFrame_ = false;
        for (auto& b : blocks_) { b.reset(); }
        return true;
    }

    std::uint8_t* dstBase = nullptr;
    std::size_t dstCap = 0U;
    if (cbs.acquireDst != nullptr) {
        dstBase = cbs.acquireDst(cbs.ctx, totalFrameBytes, dstCap);
        if (dstBase == nullptr || totalFrameBytes > dstCap) {
            reset();
            return false;
        }
    } else {
        if (totalFrameBytes > assembled_.capacity()) {
            reset();
            return false;
        }
        assembled_.resize(totalFrameBytes);
        dstBase = assembled_.data();
        dstCap = assembled_.capacity();
    }

    std::size_t writeOff = 0U;
    for (std::uint8_t b = 0U; b < expectedBlocks_; ++b) {
        const FecBlock& block = blocks_[b];
        for (std::uint16_t s = 0U; s < block.dataShards; ++s) {
            const std::uint8_t* src =
                block.storage.data() + (static_cast<std::size_t>(s) * kMaxShardPayloadBytes);
            std::size_t copyLen = block.lengths[s];
            std::size_t skip = 0U;
            // Shard 0 of block 0 begins with the 8-byte GameStream frame header.
            if (b == 0U && s == 0U && copyLen > kFrameHeaderBytes) {
                skip = kFrameHeaderBytes;
                copyLen -= kFrameHeaderBytes;
            }
            if (writeOff + copyLen > dstCap) {
                reset();
                return false;
            }
            std::memcpy(dstBase + writeOff, src + skip, copyLen);
            writeOff += copyLen;
        }
    }

    if (cbs.onFrame != nullptr && writeOff > 0U) {
        FrameReady ready;
        ready.frameIndex = currentFrameIndex_;
        ready.data = dstBase;
        ready.size = writeOff;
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
        cbs.onFrame(cbs.ctx, ready);
    }

    hasFrame_ = false;
    for (auto& b : blocks_) { b.reset(); }
    return true;
}

AudioReassembler::AudioReassembler() : rs_(kAudioFecTotalShards) {}

void AudioReassembler::reset() noexcept {
    hasBlock_ = false;
    blockBaseSeq_ = 0U;
    nextEmit_ = 0U;
    present_.fill(false);
    emitted_.fill(false);
    lengths_.fill(0U);
}

void AudioReassembler::setAudioEncryption(bool enabled, const std::array<std::uint8_t, 16>& rikey,
                                          std::uint32_t rikeyId) noexcept {
    audioEncrypted_ = enabled;
    cipher_.setKey(rikey, rikeyId);
}

void AudioReassembler::emitDataShard(std::size_t shardIdx, const Callbacks& cbs) noexcept {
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
    if (cbs.onOpus != nullptr && len > 0U) { cbs.onOpus(cbs.ctx, seq, src, len); }
}

void AudioReassembler::flushBlock(const Callbacks& cbs) noexcept {
    if (!hasBlock_) { return; }
    std::size_t have = 0U;
    std::uint16_t maxLen = 0U;
    for (std::size_t i = 0U; i < kAudioFecTotalShards; ++i) {
        if (present_[i]) {
            ++have;
            maxLen = std::max(maxLen, lengths_[i]);
        }
    }
    if (have >= kAudioFecDataShards && maxLen > 0U && maxLen <= kMaxAudioPayload) {
        if (rs_.rebuild(kAudioFecDataShards, kAudioFecTotalShards, maxLen, present_.data(),
                        shards_[0].data(), kMaxAudioPayload)) {
            for (std::size_t i = 0U; i < kAudioFecDataShards; ++i) {
                if (!present_[i]) {
                    present_[i] = true;
                    lengths_[i] = maxLen;
                }
            }
        }
    }
    for (std::size_t i = nextEmit_; i < kAudioFecDataShards; ++i) { emitDataShard(i, cbs); }
    reset();
}

void AudioReassembler::pushDatagram(const std::uint8_t* data, std::size_t len,
                                    const Callbacks& cbs) noexcept {
    if (data == nullptr || len <= kRtpHeaderBytes) { return; }
    const auto rtp = parseRtpHeader(data, len);
    if (!rtp.has_value()) { return; }

    const std::uint8_t* payload = data + kRtpHeaderBytes;
    const std::size_t payloadLen = len - kRtpHeaderBytes;

    if (rtp->payloadType == kAudioRtpPayloadFec) {
        constexpr std::size_t kAudioFecHeaderBytes = 12U;
        if (payloadLen <= kAudioFecHeaderBytes) { return; }
        const std::uint8_t fecShardIdx = payload[0];
        const std::uint16_t baseSeq = bits::loadBe16(payload + 2);
        const std::size_t parityLen = payloadLen - kAudioFecHeaderBytes;
        if (fecShardIdx >= kAudioFecParityShards || parityLen > kMaxAudioPayload) { return; }

        if (!hasBlock_) {
            hasBlock_ = true;
            blockBaseSeq_ = baseSeq;
            nextEmit_ = 0U;
        } else if (baseSeq != blockBaseSeq_) {
            if (!isSeqNewer16(baseSeq, blockBaseSeq_)) { return; }
            flushBlock(cbs);
            hasBlock_ = true;
            blockBaseSeq_ = baseSeq;
            nextEmit_ = 0U;
        }
        const std::size_t slot = kAudioFecDataShards + fecShardIdx;
        std::memcpy(shards_[slot].data(), payload + kAudioFecHeaderBytes, parityLen);
        if (parityLen < kMaxAudioPayload) {
            std::memset(shards_[slot].data() + parityLen, 0, kMaxAudioPayload - parityLen);
        }
        lengths_[slot] = static_cast<std::uint16_t>(parityLen);
        present_[slot] = true;

        std::size_t have = 0U;
        for (std::size_t i = 0U; i < kAudioFecTotalShards; ++i) {
            if (present_[i]) { ++have; }
        }
        if (have >= kAudioFecDataShards) { flushBlock(cbs); }
        return;
    }

    if (payloadLen > kMaxAudioPayload) { return; }
    const auto blockBase =
        static_cast<std::uint16_t>(rtp->sequence - (rtp->sequence % kAudioFecDataShards));
    const std::size_t shardIdx = rtp->sequence % kAudioFecDataShards;

    if (!hasBlock_) {
        hasBlock_ = true;
        blockBaseSeq_ = blockBase;
        nextEmit_ = 0U;
    } else if (blockBase != blockBaseSeq_) {
        if (!isSeqNewer16(blockBase, blockBaseSeq_)) { return; }
        flushBlock(cbs);
        hasBlock_ = true;
        blockBaseSeq_ = blockBase;
        nextEmit_ = 0U;
    }

    std::memcpy(shards_[shardIdx].data(), payload, payloadLen);
    if (payloadLen < kMaxAudioPayload) {
        std::memset(shards_[shardIdx].data() + payloadLen, 0, kMaxAudioPayload - payloadLen);
    }
    lengths_[shardIdx] = static_cast<std::uint16_t>(payloadLen);
    present_[shardIdx] = true;

    // Emit all contiguous ready data shards in order (handles reordered arrival,
    // e.g. shard 1 before shard 0, emitting 0 and 1 immediately once 0 arrives).
    while (nextEmit_ < kAudioFecDataShards && present_[nextEmit_]) {
        emitDataShard(nextEmit_, cbs);
        ++nextEmit_;
    }

    if (nextEmit_ >= kAudioFecDataShards) { reset(); }
}

void AudioReassembler::pushDatagram(
    const std::uint8_t* data, std::size_t len,
    const std::function<void(std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen)>&
        onOpusPacket) noexcept {
    Callbacks cbs;
    cbs.ctx = const_cast<std::function<void(std::uint16_t, const std::uint8_t*, std::size_t)>*>(
        &onOpusPacket);
    cbs.onOpus = [](void* raw, std::uint16_t seq, const std::uint8_t* opus,
                    std::size_t opusLen) noexcept {
        const auto* fn = static_cast<
            const std::function<void(std::uint16_t, const std::uint8_t*, std::size_t)>*>(raw);
        if (fn != nullptr && *fn) { (*fn)(seq, opus, opusLen); }
    };
    pushDatagram(data, len, cbs);
}

} // namespace dish::moonrtp
