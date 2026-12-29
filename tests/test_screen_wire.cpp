// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Byte-for-byte verification of dish::screen media-lane wire codecs, HKDF-SHA256
// key derivation, viewerTag, AEAD seal/open (both ChaCha20-Poly1305 and
// AES-256-GCM), shard planning, GF(2^8) Cauchy parity & rebuild, full VIDEO
// flights, and REPAIR exchanges against satellite's screen-v1.json /
// screen_vectors.h test vectors.

#include "core/util/Hex.h"
#include "core/screen/FrameStore.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardPlan.h"
#include "core/screen/ShardRebuild.h"
#include "fixtures/screen-vectors/screen_vectors.h"

#include <catch2/catch_test_macros.hpp>

#include <sodium.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace dish::screen;

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes fromHexOrFail(const char* hex) {
    const auto parsed = dish::util::fromHex(hex);
    REQUIRE(parsed.has_value());
    return *parsed;
}

template <std::size_t N> std::array<std::uint8_t, N> hexArray(const char* hex) {
    const Bytes bytes = fromHexOrFail(hex);
    REQUIRE(bytes.size() == N);
    std::array<std::uint8_t, N> out{};
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return out;
}

std::string sha256Hex(const Bytes& bytes) {
    std::array<std::uint8_t, crypto_hash_sha256_BYTES> digest{};
    crypto_hash_sha256(digest.data(), bytes.data(), bytes.size());
    return dish::util::toHex(digest.data(), digest.size());
}

// pattern(length, seed): byte(i) = (i*131 + (i>>8)*17 + seed) & 0xFF
Bytes patternBytes(std::size_t length, std::uint32_t seed) {
    Bytes out(length);
    for (std::size_t i = 0; i < length; ++i) {
        out[i] = static_cast<std::uint8_t>(((i * 131U) + ((i >> 8U) * 17U) + seed) & 0xFFU);
    }
    return out;
}

struct VectorKeys {
    PairingKey pairing{};
    StreamSalt streamSalt{};
    ViewerSalt viewerSalt;
    MediaKey up;
    MediaKey down;
};

VectorKeys loadVectorKeys() {
    VectorKeys k;
    k.pairing = hexArray<kPairingKeyBytes>(screen_vectors::kPairingKey);
    k.streamSalt = hexArray<kStreamSaltBytes>(screen_vectors::kStreamSalt);
    const auto vs = hexArray<kViewerSaltBytes>(screen_vectors::kViewerSalt);
    std::copy(vs.begin(), vs.end(), k.viewerSalt.data());
    k.up = deriveMediaKey(k.pairing, k.streamSalt, k.viewerSalt, Direction::ClientToHost,
                          screen_vectors::kStreamId);
    k.down = deriveMediaKey(k.pairing, k.streamSalt, k.viewerSalt, Direction::HostToClient,
                            screen_vectors::kStreamId);
    return k;
}

} // namespace

TEST_CASE("screen-v1: HKDF-SHA256 media keys and viewerTag match byte-for-byte",
          "[screen][vectors]") {
    REQUIRE(sodium_init() >= 0);
    const VectorKeys k = loadVectorKeys();
    const ViewerTag tag = viewerTagOf(k.viewerSalt);

    CHECK(dish::util::toHex(tag.data(), tag.size()) == screen_vectors::kViewerTag);
    CHECK(dish::util::toHex(k.up.data(), k.up.size()) == screen_vectors::kUpKey);
    CHECK(dish::util::toHex(k.down.data(), k.down.size()) == screen_vectors::kDownKey);
}

TEST_CASE("screen-v1: all 34 sealed datagrams encode, seal, open, and round-trip byte-for-byte",
          "[screen][vectors]") {
    REQUIRE(sodium_init() >= 0);
    const VectorKeys k = loadVectorKeys();

    std::size_t verified = 0;
    std::size_t skippedAes = 0;

    for (const screen_vectors::Datagram& vec : screen_vectors::kDatagrams) {
        INFO("vector=" << vec.name << " aead=" << vec.aead);
        const auto cipher = mediaCipherFromName(vec.aead);
        REQUIRE(cipher.has_value());
        if (*cipher == MediaCipher::Aes256Gcm && !hasHardwareAes()) {
            ++skippedAes;
            continue;
        }

        const Bytes expectedInner = fromHexOrFail(vec.inner);
        const Bytes expectedDatagram = fromHexOrFail(vec.datagram);

        MediaSeal seal;
        REQUIRE(seal.arm(*cipher, vec.up ? k.up : k.down, screen_vectors::kStreamId));

        // 1. Seal expected inner -> must equal expected datagram byte-for-byte.
        Bytes sealed(expectedInner.size() + kMediaOverheadBytes);
        const std::size_t written =
            seal.seal(vec.packetNumber, expectedInner.data(), expectedInner.size(), sealed.data());
        REQUIRE(written == expectedDatagram.size());
        CHECK(sealed == expectedDatagram);

        // 2. Open expected datagram -> must equal expected inner byte-for-byte.
        Bytes copy = expectedDatagram;
        std::uint64_t pktNo = 0;
        REQUIRE(seal.readHeader(copy.data(), copy.size(), pktNo));
        CHECK(pktNo == vec.packetNumber);
        const std::uint8_t* opened = nullptr;
        std::size_t openedLen = 0;
        REQUIRE(seal.open(copy.data(), copy.size(), opened, openedLen));
        REQUIRE(openedLen == expectedInner.size());
        CHECK(std::memcmp(opened, expectedInner.data(), openedLen) == 0);

        // 3. Decode inner -> re-encode -> must equal expected inner byte-for-byte.
        const std::span<const std::uint8_t> innerSpan(opened, openedLen);
        Bytes reencoded(expectedInner.size());
        std::size_t reencodedLen = 0;
        switch (mediaKindOf(innerSpan)) {
        case MediaKind::Ping: {
            const auto msg = decodePing(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodePing(*msg, reencoded);
            break;
        }
        case MediaKind::Pong: {
            const auto msg = decodePong(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodePong(*msg, reencoded);
            break;
        }
        case MediaKind::Probe: {
            const auto msg = decodeProbe(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeProbe(*msg, innerSpan.size(), reencoded);
            break;
        }
        case MediaKind::ProbeAck: {
            const auto msg = decodeProbeAck(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeProbeAck(*msg, reencoded);
            break;
        }
        case MediaKind::Idle: {
            const auto msg = decodeIdle(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeIdle(*msg, reencoded);
            break;
        }
        case MediaKind::End: {
            const auto msg = decodeEnd(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeEnd(*msg, reencoded);
            break;
        }
        case MediaKind::Audio: {
            const auto msg = decodeAudio(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeAudio(msg->header, msg->primary, msg->previous, reencoded);
            break;
        }
        case MediaKind::Report: {
            const auto msg = decodeReport(innerSpan);
            REQUIRE(msg.has_value());
            reencodedLen = encodeReport(*msg, reencoded);
            break;
        }
        default:
            FAIL("Unexpected MediaKind in datagram vector");
        }
        REQUIRE(reencodedLen == expectedInner.size());
        CHECK(reencoded == expectedInner);
        ++verified;
    }

    CHECK(verified + skippedAes == std::size(screen_vectors::kDatagrams));
    CHECK(verified >= std::size(screen_vectors::kDatagrams) / 2);
}

TEST_CASE("screen-v1: all 15 ShardPlan vectors match", "[screen][vectors]") {
    for (const screen_vectors::Plan& vec : screen_vectors::kPlans) {
        INFO("frameBytes=" << vec.frameBytes << " shardLimit=" << vec.shardLimit);
        const ShardPlan plan = planFrame(vec.frameBytes, vec.shardLimit);
        REQUIRE(plan.valid());
        CHECK(plan.dataShards == vec.dataShards);
        CHECK(plan.shardBytes == vec.shardSize);
        CHECK(plan.blocks == vec.blocks);
        REQUIRE(plan.blocks == vec.blockData.size());
        for (std::uint32_t b = 0; b < plan.blocks; ++b) {
            CHECK(plan.blockDataShards(b) == vec.blockData[b]);
        }
        const ShardPlan fromHdr = planFromHeader(vec.frameBytes, vec.dataShards);
        CHECK(fromHdr.valid());
        CHECK(fromHdr.shardBytes == plan.shardBytes);
        CHECK(fromHdr.blocks == plan.blocks);
    }
}

TEST_CASE("screen-v1: all 5 parity tables match byte-for-byte", "[screen][vectors]") {
    for (const screen_vectors::Parity& vec : screen_vectors::kParity) {
        REQUIRE(vec.data.size() == vec.blockDataShards);
        Bytes contiguous(static_cast<std::size_t>(vec.blockDataShards) * vec.shardSize, 0U);
        for (std::size_t i = 0; i < vec.data.size(); ++i) {
            const Bytes shard = fromHexOrFail(vec.data[i]);
            REQUIRE(shard.size() <= vec.shardSize);
            std::copy(shard.begin(), shard.end(),
                      contiguous.begin() + static_cast<std::ptrdiff_t>(i * vec.shardSize));
        }
        Bytes computed(vec.shardSize);
        for (const screen_vectors::ParityRow& row : vec.rows) {
            computeParityRow(contiguous.data(), vec.shardSize, vec.blockDataShards,
                             static_cast<std::uint8_t>(row.row), computed.data(), vec.shardSize);
            CHECK(dish::util::toHex(computed.data(), computed.size()) == row.parity);
        }
    }
}

TEST_CASE("screen-v1: all 4 Cauchy RS block rebuilds match byte-for-byte", "[screen][vectors]") {
    REQUIRE(sodium_init() >= 0);
    for (const screen_vectors::Rebuild& vec : screen_vectors::kRebuilds) {
        const std::size_t totalBytes =
            static_cast<std::size_t>(vec.blockDataShards) * vec.shardSize;
        Bytes original(totalBytes);
        for (std::uint32_t p = 0; p < vec.blockDataShards; ++p) {
            const Bytes shard = patternBytes(vec.shardSize, vec.seed + p);
            std::copy(shard.begin(), shard.end(),
                      original.begin() +
                          static_cast<std::ptrdiff_t>(static_cast<std::size_t>(p) * vec.shardSize));
        }
        REQUIRE(sha256Hex(original) == vec.dataSha256);

        Bytes working = original;
        MissingShards missing;
        for (const std::uint16_t lost : vec.lostPositions) {
            missing.positions[missing.count++] = static_cast<std::uint8_t>(lost);
            std::memset(working.data() + (static_cast<std::size_t>(lost) * vec.shardSize), 0xEE,
                        vec.shardSize);
        }
        REQUIRE(vec.parity.size() == missing.count);

        Bytes parityBuf(vec.parity.size() * vec.shardSize);
        std::vector<std::uint8_t> rows;
        rows.reserve(vec.parity.size());
        for (std::size_t j = 0; j < vec.parity.size(); ++j) {
            const Bytes pBytes = fromHexOrFail(vec.parity[j].parity);
            REQUIRE(pBytes.size() == vec.shardSize);
            std::copy(pBytes.begin(), pBytes.end(),
                      parityBuf.begin() + static_cast<std::ptrdiff_t>(j * vec.shardSize));
            rows.push_back(static_cast<std::uint8_t>(vec.parity[j].row));
        }

        rebuildBlock(BlockShards{working.data(), vec.shardSize, vec.blockDataShards,
                                 parityBuf.data(), vec.shardSize, rows.data(), vec.shardSize},
                     missing);
        CHECK(working == original);
        CHECK(sha256Hex(working) == vec.dataSha256);
    }
}

TEST_CASE("screen-v1: all 4 full VIDEO flights seal and reassemble byte-for-byte",
          "[screen][vectors]") {
    REQUIRE(sodium_init() >= 0);
    const VectorKeys k = loadVectorKeys();

    for (const screen_vectors::Flight& vec : screen_vectors::kFlights) {
        INFO("flight=" << vec.name << " aead=" << vec.aead);
        const auto cipher = mediaCipherFromName(vec.aead);
        REQUIRE(cipher.has_value());
        if (*cipher == MediaCipher::Aes256Gcm && !hasHardwareAes()) { continue; }

        const ShardPlan plan = planFrame(vec.frameBytes, vec.shardLimit);
        REQUIRE(plan.valid());
        CHECK(plan.dataShards == vec.dataShards);
        CHECK(plan.shardBytes == vec.shardSize);
        CHECK(plan.blocks == vec.blocks);

        const Bytes frame = patternBytes(vec.frameBytes, vec.seed);
        Bytes paddedFrame(static_cast<std::size_t>(plan.dataShards) * plan.shardBytes, 0U);
        std::copy(frame.begin(), frame.end(), paddedFrame.begin());

        MediaSeal downSeal;
        REQUIRE(downSeal.arm(*cipher, k.down, screen_vectors::kStreamId));

        crypto_hash_sha256_state shardsHash{};
        crypto_hash_sha256_state dgramsHash{};
        crypto_hash_sha256_init(&shardsHash);
        crypto_hash_sha256_init(&dgramsHash);

        FrameStore store(vec.frameBytes);
        const std::uint32_t totalShards = plan.dataShards + vec.parityShards;
        Bytes inner(kVideoHeaderBytes + plan.shardBytes);
        Bytes datagram(kVideoHeaderBytes + plan.shardBytes + kMediaOverheadBytes);
        Bytes parityRowBuf(plan.shardBytes);

        for (std::uint32_t s = 0; s < totalShards; ++s) {
            VideoHeader hdr;
            hdr.flags = vec.flags;
            hdr.frame = vec.frame;
            hdr.refFrame = vec.refFrame;
            hdr.frameBytes = vec.frameBytes;
            hdr.dataShards = static_cast<std::uint16_t>(plan.dataShards);
            hdr.parityShards = static_cast<std::uint16_t>(vec.parityShards);
            hdr.shard = static_cast<std::uint16_t>(s);
            hdr.sendTimeUs = vec.sendTimeUsBase + (s * vec.sendTimeUsStep);
            hdr.captureAgeUs = vec.captureAgeUs;

            std::size_t shardLen = 0;
            const std::uint8_t* shardData = nullptr;
            if (s < plan.dataShards) {
                shardLen = plan.bytesOf(s);
                shardData = paddedFrame.data() + plan.offsetOf(s);
            } else {
                const std::uint32_t block = plan.blockOf(s);
                const std::uint32_t row = plan.rowOf(s);
                const std::size_t offset = static_cast<std::size_t>(block) * plan.shardBytes;
                const std::size_t stride = static_cast<std::size_t>(plan.blocks) * plan.shardBytes;
                computeParityRow(paddedFrame.data() + offset, stride, plan.blockDataShards(block),
                                 static_cast<std::uint8_t>(row), parityRowBuf.data(),
                                 plan.shardBytes);
                shardLen = plan.shardBytes;
                shardData = parityRowBuf.data();
            }

            crypto_hash_sha256_update(&shardsHash, shardData, shardLen);

            REQUIRE(encodeVideoHeader(hdr, inner) == kVideoHeaderBytes);
            std::memcpy(inner.data() + kVideoHeaderBytes, shardData, shardLen);
            const std::size_t innerLen = kVideoHeaderBytes + shardLen;
            const std::size_t dgramLen =
                downSeal.seal(vec.firstPacketNumber + s, inner.data(), innerLen, datagram.data());
            crypto_hash_sha256_update(&dgramsHash, datagram.data(), dgramLen);

            if (s == 0U) {
                CHECK(dish::util::toHex(datagram.data(), dgramLen) == vec.firstDatagram);
            }
            if (s + 1U == totalShards) {
                CHECK(dish::util::toHex(datagram.data(), dgramLen) == vec.lastDatagram);
            }

            // Open and place into FrameStore (only need to decode keyframes in standalone store).
            Bytes openedBuf(datagram.begin(),
                            datagram.begin() + static_cast<std::ptrdiff_t>(dgramLen));
            const std::uint8_t* plainPtr = nullptr;
            std::size_t plainLen = 0;
            REQUIRE(downSeal.open(openedBuf.data(), openedBuf.size(), plainPtr, plainLen));
            const auto decoded = decodeVideo(std::span<const std::uint8_t>(plainPtr, plainLen));
            REQUIRE(decoded.has_value());
            if (decoded->header.keyframe()) {
                store.place(decoded->header, decoded->shard.data(), decoded->shard.size(),
                            1000U + s);
            }
        }

        std::array<std::uint8_t, crypto_hash_sha256_BYTES> shardsDigest{};
        std::array<std::uint8_t, crypto_hash_sha256_BYTES> dgramsDigest{};
        crypto_hash_sha256_final(&shardsHash, shardsDigest.data());
        crypto_hash_sha256_final(&dgramsHash, dgramsDigest.data());
        CHECK(dish::util::toHex(shardsDigest.data(), shardsDigest.size()) == vec.shardsSha256);
        CHECK(dish::util::toHex(dgramsDigest.data(), dgramsDigest.size()) == vec.datagramsSha256);

        if ((vec.flags & kVideoFlagKeyframe) != 0U) {
            ReadyFrame ready;
            REQUIRE(store.nextReady(ready));
            REQUIRE(ready.len == vec.frameBytes);
            CHECK(std::memcmp(ready.bytes, frame.data(), vec.frameBytes) == 0);
        }
    }
}

TEST_CASE("screen-v1: all 3 repair exchanges verify REPORT and REPAIR shards byte-for-byte",
          "[screen][vectors]") {
    REQUIRE(sodium_init() >= 0);
    const VectorKeys k = loadVectorKeys();

    for (const screen_vectors::Repair& vec : screen_vectors::kRepairs) {
        INFO("repair=" << vec.name);
        const auto cipher = mediaCipherFromName(vec.aead);
        REQUIRE(cipher.has_value());
        if (*cipher == MediaCipher::Aes256Gcm && !hasHardwareAes()) { continue; }

        // Locate the matching flight.
        const screen_vectors::Flight* flight = nullptr;
        for (const auto& f : screen_vectors::kFlights) {
            if (std::strcmp(f.name, vec.flight) == 0) {
                flight = &f;
                break;
            }
        }
        REQUIRE(flight != nullptr);

        // 1. Verify REPORT inner + sealed datagram.
        MediaSeal upSeal;
        REQUIRE(upSeal.arm(*cipher, k.up, screen_vectors::kStreamId));
        Bytes reportDgram = fromHexOrFail(vec.reportDatagram);
        const std::uint8_t* reportPlain = nullptr;
        std::size_t reportPlainLen = 0;
        REQUIRE(upSeal.open(reportDgram.data(), reportDgram.size(), reportPlain, reportPlainLen));
        CHECK(dish::util::toHex(reportPlain, reportPlainLen) == vec.report);

        const auto report =
            decodeReport(std::span<const std::uint8_t>(reportPlain, reportPlainLen));
        REQUIRE(report.has_value());
        CHECK(report->gap);
        CHECK(report->gapFrame == flight->frame);
        Bytes reencodedReport(reportPlainLen);
        REQUIRE(encodeReport(*report, reencodedReport) == reportPlainLen);
        CHECK(dish::util::toHex(reencodedReport.data(), reencodedReport.size()) == vec.report);

        // 2. Verify every REPAIR shard datagram opens cleanly and matches computed parity!
        MediaSeal downSeal;
        REQUIRE(downSeal.arm(*cipher, k.down, screen_vectors::kStreamId));

        const ShardPlan plan = planFrame(flight->frameBytes, flight->shardLimit);
        const Bytes frame = patternBytes(flight->frameBytes, flight->seed);
        Bytes paddedFrame(static_cast<std::size_t>(plan.dataShards) * plan.shardBytes, 0U);
        std::copy(frame.begin(), frame.end(), paddedFrame.begin());

        Bytes computedParity(plan.shardBytes);
        for (std::size_t idx = 0; idx < vec.shards.size(); ++idx) {
            const screen_vectors::RepairShard& rs = vec.shards[idx];
            Bytes dgram = fromHexOrFail(rs.datagram);
            std::uint64_t pktNo = 0;
            REQUIRE(downSeal.readHeader(dgram.data(), dgram.size(), pktNo));
            CHECK(pktNo == vec.firstPacketNumber + idx);

            const std::uint8_t* plain = nullptr;
            std::size_t plainLen = 0;
            REQUIRE(downSeal.open(dgram.data(), dgram.size(), plain, plainLen));
            const auto video = decodeVideo(std::span<const std::uint8_t>(plain, plainLen));
            REQUIRE(video.has_value());
            CHECK(video->header.repair());
            CHECK(video->header.flags == vec.flags);
            CHECK(video->header.frame == flight->frame);
            CHECK(video->header.shard == rs.shard);
            CHECK(plan.blockOf(video->header.shard) == rs.block);
            CHECK(plan.rowOf(video->header.shard) == rs.row);

            const std::size_t offset = static_cast<std::size_t>(rs.block) * plan.shardBytes;
            const std::size_t stride = static_cast<std::size_t>(plan.blocks) * plan.shardBytes;
            computeParityRow(paddedFrame.data() + offset, stride, plan.blockDataShards(rs.block),
                             static_cast<std::uint8_t>(rs.row), computedParity.data(),
                             plan.shardBytes);
            REQUIRE(video->shard.size() == computedParity.size());
            CHECK(std::memcmp(video->shard.data(), computedParity.data(), computedParity.size()) ==
                  0);
        }
    }
}
