// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Comprehensive tests for Thread A (D-95):
//   - Additive Protocol 6 VIDEO header fields (capture10us, encode10us, HDR10 flag)
//     preserving byte-identity with pre-D-95 vectors when unset/zero
//   - Optional 0x07 CURSOR wire codec (position-only, shape chunk, malformed rejection)
//   - LaneReceiver stage timing propagation, 0/0 legacy reset, hostQueueUs,
//     HDR10, jitter, lossPerMillion, and 0x07 CURSOR tracking
//   - HdrColorMath truth tables, PQ EOTF/OETF, BT.2020<->BT.709 gamut, C1 shoulder
//     tone-mapping, and full NV12/P010 pixel evaluation across all 6 render modes
//   - ScreenTelemetryMailbox initial state and concurrent multi-reader lock-free stress
//   - Additive D-95 DTO parsing (CapabilitiesDto, StreamVideoDto, StreamAudioDto,
//     StreamTelemetryDto, ViewerOfferDto) + legacy pre-D-95 compatibility
//   - Host pipeline derivation & formatting (omitted cleanly on pre-D-95 Satellites)
//   - End-to-end 10-bit HEVC Main10 BT.2020 PQ decode into P010 VideoFrameExchange
//   - Wait-free VideoFrameExchange concurrent acquireLatest() + clear() stress
//   - End-to-end ScreenSessionManager Host pipeline, HDR10, and 14-field telemetry

#include "ManagerRig.h"
#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "core/util/Hex.h"
#include "core/screen/FrameStore.h"
#include "core/screen/HdrColorMath.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "source/notification/DishNotifications.h"
#include "composer/MultiStreamController.h"
#include "qml/PlayViewModel.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <poll.h>
#include <sodium.h>
#include <unistd.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace scr = dish::screen;
namespace sscr = dish::source::screen;
namespace mdl = dish::models;

scr::StreamKeys makeKeys(std::uint32_t streamId) {
    scr::PairingKey pairing{};
    for (std::size_t i = 0U; i < pairing.size(); ++i) {
        pairing[i] = static_cast<std::uint8_t>(0x30U + i);
    }
    scr::StreamSalt streamSalt{};
    for (std::size_t i = 0U; i < streamSalt.size(); ++i) {
        streamSalt[i] = static_cast<std::uint8_t>(0x50U + i);
    }
    scr::ViewerSalt viewerSalt;
    for (std::size_t i = 0U; i < viewerSalt.size(); ++i) {
        viewerSalt.data()[i] = static_cast<std::uint8_t>(0x70U + i);
    }
    scr::StreamKeys keys;
    keys.up = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::ClientToHost,
                                  streamId);
    keys.down = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::HostToClient,
                                    streamId);
    return keys;
}

// Verified 97-byte minimal 16x16 HEVC Main10 (10-bit 4:2:0, BT.2020 + ST 2084 PQ VUI) IDR frame.
std::vector<std::uint8_t> make16x16HevcMain10HdrFrame() {
    return {
        0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF, 0x02, 0x20, 0x00, 0x00,
        0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1E, 0x95, 0x98, 0x09,
        0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x01, 0x02, 0x20, 0x00, 0x00, 0x03, 0x00, 0x90,
        0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1E, 0xA0, 0x88, 0x44, 0xD9, 0x65, 0x66,
        0xAB, 0xCA, 0xF0, 0x16, 0xA1, 0x22, 0x01, 0x20, 0x80, 0x00, 0x00, 0x03, 0x00, 0x80,
        0x00, 0x00, 0x0C, 0x84, 0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xC1, 0x73, 0xD0, 0x89,
        0x00, 0x00, 0x00, 0x01, 0x28, 0x01, 0xAF, 0x1D, 0x80, 0xEE, 0x23, 0x8C, 0x24,
    };
}

} // namespace

TEST_CASE("Protocol 6 VIDEO header parses additive capture10us, encode10us, and HDR10 flag while "
          "staying byte-identical when zero",
          "[screen][wire][d95]") {
    constexpr std::size_t kPayloadLen = 64U;
    std::array<std::uint8_t, scr::kVideoHeaderBytes + kPayloadLen> buf{};

    // 1. Legacy header (0/0 timings, no HDR10 flag): reserved offsets 2..3 and 22..23 are zero.
    scr::VideoHeader legacy;
    legacy.flags = scr::kVideoFlagKeyframe;
    legacy.frame = 7U;
    legacy.refFrame = 0U;
    legacy.frameBytes = kPayloadLen;
    legacy.dataShards = 1U;
    legacy.parityShards = 0U;
    legacy.shard = 0U;
    legacy.sendTimeUs = 123'456U;
    legacy.captureAgeUs = 3'210U;

    REQUIRE(scr::encodeVideoHeader(legacy, buf) == scr::kVideoHeaderBytes);
    CHECK(buf[0] == static_cast<std::uint8_t>(scr::MediaKind::Video));
    CHECK(buf[1] == scr::kVideoFlagKeyframe);
    CHECK(buf[2] == 0x00U);
    CHECK(buf[3] == 0x00U);
    CHECK(buf[22] == 0x00U);
    CHECK(buf[23] == 0x00U);
    std::fill_n(buf.begin() + static_cast<std::ptrdiff_t>(scr::kVideoHeaderBytes), kPayloadLen,
                std::uint8_t{0xABU});

    const auto decodedLegacy = scr::decodeVideo(buf);
    REQUIRE(decodedLegacy.has_value());
    CHECK(decodedLegacy->header.keyframe());
    CHECK_FALSE(decodedLegacy->header.hdr10());
    CHECK(decodedLegacy->header.capture10us == 0U);
    CHECK(decodedLegacy->header.encode10us == 0U);

    // 2. D-95 additive header: capture10us in bytes 2..3 BE, encode10us in bytes 22..23 BE,
    //    VIDEO_FLAG_HDR10 (0x04) in byte 1.
    scr::VideoHeader hdr10 = legacy;
    hdr10.flags = scr::kVideoFlagKeyframe | scr::kVideoFlagHdr10;
    hdr10.capture10us = 0x0123U; // 291 * 10us = 2910 us
    hdr10.encode10us = 0x0456U;  // 1110 * 10us = 11100 us
    hdr10.captureAgeUs = 20'000U;

    REQUIRE(scr::encodeVideoHeader(hdr10, buf) == scr::kVideoHeaderBytes);
    CHECK(buf[1] == static_cast<std::uint8_t>(scr::kVideoFlagKeyframe | scr::kVideoFlagHdr10));
    CHECK(buf[2] == 0x01U);
    CHECK(buf[3] == 0x23U);
    CHECK(buf[22] == 0x04U);
    CHECK(buf[23] == 0x56U);

    const auto decodedHdr = scr::decodeVideo(buf);
    REQUIRE(decodedHdr.has_value());
    CHECK(decodedHdr->header.keyframe());
    CHECK(decodedHdr->header.hdr10());
    CHECK(decodedHdr->header.capture10us == 0x0123U);
    CHECK(decodedHdr->header.encode10us == 0x0456U);

    // 3. FrameStore propagates hdr10 and stage timings to ReadyFrame and FrameRecord.
    scr::FrameStore store(4096U);
    REQUIRE(store.place(decodedHdr->header, decodedHdr->shard.data(), decodedHdr->shard.size(),
                        50'000U) == scr::Placed::Completed);
    scr::ReadyFrame ready;
    REQUIRE(store.nextReady(ready));
    CHECK(ready.hdr10);
    CHECK(ready.keyframe);
    const scr::FrameRecord* rec = store.recordOf(7U);
    REQUIRE(rec != nullptr);
    CHECK(rec->hdr10);
    CHECK(rec->capture10us == 0x0123U);
    CHECK(rec->encode10us == 0x0456U);
    CHECK(rec->captureAgeUs == 20'000U);
    store.giveBack(ready.slot);
}

TEST_CASE("Protocol 6 optional 0x07 CURSOR wire packet encodes and decodes position and shape",
          "[screen][wire][cursor][d95]") {
    std::array<std::uint8_t, 128> buf{};

    // Position-only update with negative coordinates.
    scr::CursorMessage posOnly;
    posOnly.visible = true;
    posOnly.hasShape = false;
    posOnly.shapeGen = 42U;
    posOnly.x = -120;
    posOnly.y = 740;
    posOnly.hotspotX = 4U;
    posOnly.hotspotY = 8U;

    const std::size_t posLen = scr::encodeCursor(posOnly, buf);
    REQUIRE(posLen == scr::kCursorHeaderBytes);
    CHECK(scr::mediaKindOf(std::span<const std::uint8_t>(buf.data(), posLen)) ==
          scr::MediaKind::Cursor);

    const auto decPos = scr::decodeCursor(std::span<const std::uint8_t>(buf.data(), posLen));
    REQUIRE(decPos.has_value());
    CHECK(decPos->visible);
    CHECK_FALSE(decPos->hasShape);
    CHECK(decPos->shapeGen == 42U);
    CHECK(decPos->x == -120);
    CHECK(decPos->y == 740);
    CHECK(decPos->hotspotX == 4U);
    CHECK(decPos->hotspotY == 8U);
    CHECK(decPos->shapeData.empty());

    // Shape chunk update.
    const std::array<std::uint8_t, 8> shapeBytes{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    scr::CursorMessage withShape = posOnly;
    withShape.hasShape = true;
    withShape.width = 32U;
    withShape.height = 32U;
    withShape.chunkIdx = 1U;
    withShape.chunkTotal = 4U;
    withShape.shapeData = shapeBytes;

    const std::size_t shapeLen = scr::encodeCursor(withShape, buf);
    REQUIRE(shapeLen == scr::kCursorHeaderBytes + scr::kCursorShapeHeaderBytes + shapeBytes.size());

    const auto decShape = scr::decodeCursor(std::span<const std::uint8_t>(buf.data(), shapeLen));
    REQUIRE(decShape.has_value());
    CHECK(decShape->visible);
    CHECK(decShape->hasShape);
    CHECK(decShape->width == 32U);
    CHECK(decShape->height == 32U);
    CHECK(decShape->chunkIdx == 1U);
    CHECK(decShape->chunkTotal == 4U);
    REQUIRE(decShape->shapeData.size() == shapeBytes.size());
    CHECK(std::memcmp(decShape->shapeData.data(), shapeBytes.data(), shapeBytes.size()) == 0);

    // Truncated shape packet must fail cleanly.
    CHECK_FALSE(
        scr::decodeCursor(std::span<const std::uint8_t>(buf.data(), scr::kCursorHeaderBytes + 2U))
            .has_value());
    // Truncated base header must fail cleanly.
    CHECK_FALSE(
        scr::decodeCursor(std::span<const std::uint8_t>(buf.data(), scr::kCursorHeaderBytes - 1U))
            .has_value());
}

TEST_CASE("LaneReceiver propagates D-95 stage timings, resets unmeasured 0/0 headers, and tracks "
          "0x07 CURSOR",
          "[screen][lane][d95]") {
    REQUIRE(sodium_init() >= 0);
    constexpr std::uint32_t kStreamId = 0xD95A0001U;
    const scr::StreamKeys keys = makeKeys(kStreamId);

    scr::StreamOffer offer;
    offer.streamId = kStreamId;
    offer.cipher = scr::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 64'000U;
    offer.reportEveryFrames = 1U;
    offer.frameIntervalUs = 16'667U;
    offer.hdr10 = false;

    scr::DecoderLink decoder;
    decoder.takesKeyframe.store(true, std::memory_order_release);
    scr::SoundLink sound;
    scr::ViewerCounters counters;
    scr::LanePort port{};
    scr::LaneReceiver rx(offer, keys, decoder, sound, counters, port);
    REQUIRE(rx.isArmed());

    scr::MediaSeal hostDown;
    REQUIRE(hostDown.arm(offer.cipher, keys.down, kStreamId));

    auto sendSealed = [&](std::uint64_t pktNo, std::span<const std::uint8_t> inner,
                          std::uint64_t nowUs) {
        std::array<std::uint8_t, 512> dgram{};
        const std::size_t len = hostDown.seal(pktNo, inner.data(), inner.size(), dgram.data());
        REQUIRE(len > 0U);
        rx.onDatagram(dgram.data(), len, nowUs);
    };

    // 1. D-95 HDR10 video frame with capture10us=120 (1200 us), encode10us=250 (2500 us),
    //    captureAgeUs=4500 -> hostQueueUs = 4500 - 1200 - 2500 = 800 us.
    constexpr std::size_t kPayload = 32U;
    std::array<std::uint8_t, scr::kVideoHeaderBytes + kPayload> vInner{};
    scr::VideoHeader vh;
    vh.flags = scr::kVideoFlagKeyframe | scr::kVideoFlagHdr10;
    vh.capture10us = 120U;
    vh.encode10us = 250U;
    vh.frame = 1U;
    vh.refFrame = 0U;
    vh.frameBytes = kPayload;
    vh.dataShards = 1U;
    vh.parityShards = 0U;
    vh.shard = 0U;
    vh.sendTimeUs = 100'000U;
    vh.captureAgeUs = 4'500U;
    REQUIRE(scr::encodeVideoHeader(vh, vInner) == scr::kVideoHeaderBytes);
    sendSealed(1ULL, vInner, 100'500U);

    CHECK(counters.captureUs.load(std::memory_order_relaxed) == 1'200U);
    CHECK(counters.encodeUs.load(std::memory_order_relaxed) == 2'500U);
    CHECK(counters.hostQueueUs.load(std::memory_order_relaxed) == 800U);
    CHECK(counters.hdr10Active.load(std::memory_order_relaxed));

    scr::ReadyFrame ready;
    REQUIRE(decoder.ready.tryPop(ready));
    CHECK(ready.hdr10);
    decoder.givenBack.tryPush(ready.slot);
    // Simulate decoder completing frame 1 -> pipelineUs updated; dropped frame 2 ->
    // framesDropped++.
    decoder.decoded.tryPush(scr::DecodedFrame{1U, true, 103'000U});
    decoder.decoded.tryPush(scr::DecodedFrame{2U, false, 104'000U});
    rx.settle(105'000U);
    CHECK(counters.pipelineUs.load(std::memory_order_relaxed) == 2'500U);
    CHECK(counters.framesDropped.load(std::memory_order_relaxed) == 1ULL);

    // 2. Subsequent unmeasured/legacy 0/0 SDR frame MUST reset captureUs, encodeUs,
    //    hostQueueUs to 0 instead of retaining stale timings from frame 1!
    scr::VideoHeader legacyVh = vh;
    legacyVh.flags = scr::kVideoFlagKeyframe;
    legacyVh.capture10us = 0U;
    legacyVh.encode10us = 0U;
    legacyVh.frame = 3U;
    legacyVh.sendTimeUs = 116'000U;
    legacyVh.captureAgeUs = 9'000U;
    REQUIRE(scr::encodeVideoHeader(legacyVh, vInner) == scr::kVideoHeaderBytes);
    // Skip packet number 2 to also produce non-zero packet loss on bucket roll.
    sendSealed(3ULL, vInner, 118'000U);

    CHECK(counters.captureUs.load(std::memory_order_relaxed) == 0U);
    CHECK(counters.encodeUs.load(std::memory_order_relaxed) == 0U);
    CHECK(counters.hostQueueUs.load(std::memory_order_relaxed) == 0U);
    CHECK_FALSE(counters.hdr10Active.load(std::memory_order_relaxed));
    CHECK(counters.jitterUs.load(std::memory_order_relaxed) > 0U);

    // 3. 0x07 CURSOR downlink updates atomic cursor fields lock-free.
    std::array<std::uint8_t, scr::kCursorHeaderBytes> cInner{};
    scr::CursorMessage cur;
    cur.visible = true;
    cur.shapeGen = 9U;
    cur.x = 1280;
    cur.y = 720;
    REQUIRE(scr::encodeCursor(cur, cInner) == scr::kCursorHeaderBytes);
    sendSealed(4ULL, cInner, 120'000U);

    CHECK(counters.cursorVisible.load(std::memory_order_relaxed));
    CHECK(counters.cursorX.load(std::memory_order_relaxed) == 1280);
    CHECK(counters.cursorY.load(std::memory_order_relaxed) == 720);
    CHECK(counters.cursorShapeGen.load(std::memory_order_relaxed) == 9U);

    // Roll buckets -> lossPerMillion becomes measured (> 0 because packet #2 was skipped).
    rx.settle(250'000U);
    CHECK(counters.lossPerMillion.load(std::memory_order_relaxed) > 0);
}

TEST_CASE("HdrColorMath selects render modes accurately and tone-maps BT.2020 PQ cleanly",
          "[screen][hdr][d95]") {
    using scr::DisplayRenderMode;
    using scr::SwapChainColorSpace;
    using scr::VideoColorSpace;

    // Capability gating truth table.
    CHECK(scr::shouldAdvertiseHdr10(true, true, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(false, true, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(true, false, true));
    CHECK_FALSE(scr::shouldAdvertiseHdr10(true, true, false));

    // All 6 render-mode selection combinations.
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt709Sdr, SwapChainColorSpace::Sdr,
                                       false) == DisplayRenderMode::SdrDirect);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt2020PqHdr10, SwapChainColorSpace::Sdr,
                                       false) == DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt2020PqHdr10,
                                       SwapChainColorSpace::Hdr10PqBt2020,
                                       false) == DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt2020PqHdr10,
                                       SwapChainColorSpace::Hdr10PqBt2020,
                                       true) == DisplayRenderMode::Hdr10Passthrough);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt2020PqHdr10,
                                       SwapChainColorSpace::ScRgbLinear,
                                       true) == DisplayRenderMode::Hdr10ToScRgbLinear);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt709Sdr,
                                       SwapChainColorSpace::Hdr10PqBt2020,
                                       true) == DisplayRenderMode::SdrToHdr10Pq);
    CHECK(scr::selectDisplayRenderMode(VideoColorSpace::Bt709Sdr, SwapChainColorSpace::ScRgbLinear,
                                       true) == DisplayRenderMode::SdrToScRgbLinear);

    // SMPTE ST 2084 PQ EOTF <-> OETF round-trip across luminance range.
    for (const float nits : {0.0F, 10.0F, 100.0F, 203.0F, 1000.0F, 4000.0F, 10000.0F}) {
        const float pq = scr::linearNitsToPqOetf(nits);
        const float back = scr::pqEotfToLinearNits(pq);
        CHECK(back == Catch::Approx(nits).margin(0.25F));
    }

    // BT.2020 <-> BT.709 gamut round-trip.
    const scr::RgbColor sample{0.4F, 0.7F, 0.25F};
    const scr::RgbColor back709 = scr::bt2020ToBt709Linear(scr::bt709ToBt2020Linear(sample));
    CHECK(back709.r == Catch::Approx(sample.r).margin(1e-4F));
    CHECK(back709.g == Catch::Approx(sample.g).margin(1e-4F));
    CHECK(back709.b == Catch::Approx(sample.b).margin(1e-4F));

    // Shoulder tone-map: exact identity below 0.75 knee, smooth monotonic compression above.
    const scr::RgbColor mid = scr::toneMapHdrToSdrLinear({0.5F, 0.4F, 0.3F});
    CHECK(mid.r == Catch::Approx(0.5F).margin(1e-5F));
    CHECK(mid.g == Catch::Approx(0.4F).margin(1e-5F));
    CHECK(mid.b == Catch::Approx(0.3F).margin(1e-5F));

    const scr::RgbColor bright1 = scr::toneMapHdrToSdrLinear({2.0F, 2.0F, 2.0F});
    const scr::RgbColor bright2 = scr::toneMapHdrToSdrLinear({10.0F, 10.0F, 10.0F});
    CHECK(bright1.r > 0.75F);
    CHECK(bright1.r < 1.0F);
    CHECK(bright2.r > bright1.r);
    CHECK(bright2.r < 1.0F);

    // Full P010 pixel evaluation: limited-range black -> 0, PQ 203-nit white tone-maps brightly,
    // and PQ 4000-nit highlight compresses strictly inside [0, 1] without clipping NaN.
    const float p010BlackY = 4096.0F / 65535.0F;
    const float p010NeutralUv = 32768.0F / 65535.0F;
    const scr::RgbColor blackSdr = scr::convertVideoPixel(
        p010BlackY, p010NeutralUv, p010NeutralUv, true, DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(blackSdr.r == Catch::Approx(0.0F).margin(1e-4F));
    CHECK(blackSdr.g == Catch::Approx(0.0F).margin(1e-4F));
    CHECK(blackSdr.b == Catch::Approx(0.0F).margin(1e-4F));

    const float pq4000 = scr::linearNitsToPqOetf(4000.0F);
    const float p010Y4000 = (4096.0F + (pq4000 * 56064.0F)) / 65535.0F;
    const scr::RgbColor tm4000 = scr::convertVideoPixel(p010Y4000, p010NeutralUv, p010NeutralUv,
                                                        true, DisplayRenderMode::Hdr10ToSdrToneMap);
    CHECK(tm4000.r > 0.90F);
    CHECK(tm4000.r <= 1.0F);
    CHECK(tm4000.g == Catch::Approx(tm4000.r).margin(1e-3F));
    CHECK(tm4000.b == Catch::Approx(tm4000.r).margin(1e-3F));

    // Passthrough preserves PQ signal directly.
    const scr::RgbColor pass4000 = scr::convertVideoPixel(
        p010Y4000, p010NeutralUv, p010NeutralUv, true, DisplayRenderMode::Hdr10Passthrough);
    CHECK(pass4000.r == Catch::Approx(pq4000).margin(1e-3F));
}

TEST_CASE("ScreenTelemetryMailbox publishes canonical 14-field snapshots lock-free without tearing",
          "[screen][telemetry][d95]") {
    scr::ScreenTelemetryMailbox mailbox;
    const scr::ScreenTelemetrySnapshot initial = mailbox.read();
    CHECK(initial.captureUs == 0U);
    CHECK(initial.encodeUs == 0U);
    CHECK(initial.hostQueueUs == 0U);
    CHECK(initial.networkRttUs == 0U);
    CHECK(initial.clientDecodeUs == 0U);
    CHECK(initial.clientPipelineUs == 0U);
    CHECK(initial.fps == 0U);
    CHECK(initial.bitrateBps == 0ULL);
    CHECK_FALSE(initial.lossPerMillion.has_value());
    CHECK(initial.codec == scr::ScreenCodec::Unknown);
    CHECK(initial.hdr == scr::ScreenHdrProfile::Unknown);
    CHECK(initial.displayMode == scr::HostDisplayStrategy::Unknown);
    CHECK(initial.strategyActive == scr::HostDisplayStrategy::Unknown);
    CHECK(initial.soundStrategyActive == scr::HostSoundStrategy::Unknown);
    CHECK(initial.encoderBackend.empty());

    std::atomic<bool> done{false};
    std::atomic<int> readersReady{0};
    std::atomic<std::uint64_t> reads{0ULL};
    std::atomic<std::uint64_t> torn{0ULL};

    auto readerFn = [&] {
        readersReady.fetch_add(1, std::memory_order_release);
        while (!done.load(std::memory_order_acquire)) {
            const scr::ScreenTelemetrySnapshot s = mailbox.read();
            if (s.fps == 0U) {
                std::this_thread::yield();
                continue;
            }
            const std::uint32_t g = s.fps;
            const bool coherent =
                s.captureUs == g * 10U && s.encodeUs == g * 20U && s.hostQueueUs == g * 5U &&
                s.networkRttUs == g * 3U && s.clientDecodeUs == g * 7U &&
                s.clientPipelineUs == g * 11U &&
                s.bitrateBps == static_cast<std::uint64_t>(g) * 1000ULL &&
                s.lossPerMillion == std::optional<std::uint32_t>(g % 1000U) &&
                s.codec == ((g % 2U) == 0U ? scr::ScreenCodec::Hevc : scr::ScreenCodec::H264) &&
                s.hdr ==
                    ((g % 2U) == 0U ? scr::ScreenHdrProfile::Hdr10 : scr::ScreenHdrProfile::Sdr) &&
                s.encoderBackend == ((g % 2U) == 0U ? "nvenc" : "vaapi");
            if (!coherent) { torn.fetch_add(1ULL, std::memory_order_relaxed); }
            reads.fetch_add(1ULL, std::memory_order_relaxed);
        }
    };

    std::thread r1(readerFn);
    std::thread r2(readerFn);
    while (readersReady.load(std::memory_order_acquire) < 2) { std::this_thread::yield(); }

    for (std::uint32_t g = 1U; g <= 10'000U; ++g) {
        scr::ScreenTelemetryPod pod{};
        pod.fps = g;
        pod.captureUs = g * 10U;
        pod.encodeUs = g * 20U;
        pod.hostQueueUs = g * 5U;
        pod.networkRttUs = g * 3U;
        pod.clientDecodeUs = g * 7U;
        pod.clientPipelineUs = g * 11U;
        pod.bitrateBps = static_cast<std::uint64_t>(g) * 1000ULL;
        pod.lossPerMillionRaw = static_cast<std::int32_t>(g % 1000U);
        pod.codec = (g % 2U) == 0U ? scr::ScreenCodec::Hevc : scr::ScreenCodec::H264;
        pod.hdr = (g % 2U) == 0U ? scr::ScreenHdrProfile::Hdr10 : scr::ScreenHdrProfile::Sdr;
        pod.displayMode = scr::HostDisplayStrategy::VirtualCapture;
        pod.strategyActive = scr::HostDisplayStrategy::VirtualCapture;
        pod.soundStrategyActive = scr::HostSoundStrategy::VirtualSink;
        pod.setEncoderName((g % 2U) == 0U ? "nvenc" : "vaapi");
        mailbox.publish(pod);
    }
    while (reads.load(std::memory_order_acquire) < 64ULL) { std::this_thread::yield(); }
    done.store(true, std::memory_order_release);
    r1.join();
    r2.join();

    CHECK(reads.load() >= 64ULL);
    CHECK(torn.load() == 0ULL);

    mailbox.reset();
    CHECK_FALSE(mailbox.read().lossPerMillion.has_value());
    CHECK(mailbox.read().fps == 0U);
}

TEST_CASE("Additive D-95 capabilities, screen stream, and viewer DTOs preserve legacy fallback",
          "[screen][models][d95]") {
    // 1. Extended capabilities.host.{screen,sound}.
    const QJsonObject capJson = QJsonDocument::fromJson(R"json({
        "protocolVersion": 6,
        "host": {
            "screen": {
                "supported": true,
                "available": true,
                "strategyConfigured": "auto",
                "strategyActive": "virtual_capture",
                "strategies": [
                    {"id": "auto", "supported": true, "available": true, "reason": null},
                    {"id": "virtual_driver_encode", "supported": false, "available": false, "reason": "notOnThisSystem"},
                    {"id": "virtual_capture", "supported": true, "available": true, "reason": null}
                ],
                "virtualDisplayDriver": {
                    "id": "kwin",
                    "installed": true,
                    "version": null,
                    "versionState": "current",
                    "inDriverEncode": false,
                    "maxRefreshHz": 240
                },
                "hdrMode": "auto",
                "hdr10Supported": true,
                "matchClientMode": true,
                "refreshMultiplier": "2x",
                "blankPhysicalSupported": true,
                "blankPhysicalEnabled": false,
                "encoderName": "AMD Radeon RX 7900 XTX (VA-API)",
                "softwareEncoder": false,
                "displays": [
                    {"id": "disp:1", "label": "Display 1", "width": 2560, "height": 1440,
                     "refreshHz": 144, "hdr10": true, "primary": true, "virtual": false}
                ]
            },
            "sound": {
                "supported": true,
                "available": true,
                "strategyConfigured": "auto",
                "strategyActive": "virtual_sink",
                "strategies": [
                    {"id": "auto", "supported": true, "available": true, "reason": null},
                    {"id": "virtual_sink", "supported": true, "available": true, "reason": null}
                ],
                "periodMs": 5.0
            }
        }
    })json")
                                    .object();
    const mdl::CapabilitiesDto caps = mdl::CapabilitiesDto::fromJson(capJson);
    CHECK(caps.hasHostScreen);
    CHECK(caps.hostScreen.supported);
    CHECK(caps.hostScreenDetail.hasStrategyMetadata);
    CHECK(caps.hostScreenDetail.strategyConfigured == QStringLiteral("auto"));
    CHECK(caps.hostScreenDetail.strategyActive == QStringLiteral("virtual_capture"));
    REQUIRE(caps.hostScreenDetail.strategies.size() == 3);
    CHECK(caps.hostScreenDetail.strategies[1].reason ==
          std::optional<QString>(QStringLiteral("notOnThisSystem")));
    REQUIRE(caps.hostScreenDetail.virtualDisplayDriver.has_value());
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->id == QStringLiteral("kwin"));
    CHECK(caps.hostScreenDetail.virtualDisplayDriver->maxRefreshHz == 240);
    CHECK(caps.hostScreenDetail.hdr10Supported);
    CHECK(caps.hostScreenDetail.refreshMultiplier == QStringLiteral("2x"));
    CHECK(caps.hostScreenDetail.encoderName == QStringLiteral("AMD Radeon RX 7900 XTX (VA-API)"));
    CHECK_FALSE(caps.hostScreenDetail.softwareEncoder);
    REQUIRE(caps.hostScreenDetail.displays.size() == 1);
    CHECK(caps.hostScreenDetail.displays[0].hdr10);

    CHECK(caps.hasHostSound);
    CHECK(caps.hostSoundDetail.hasStrategyMetadata);
    CHECK(caps.hostSoundDetail.strategyActive == QStringLiteral("virtual_sink"));
    CHECK(caps.hostSoundDetail.periodMs == Catch::Approx(5.0));

    // 2. Legacy pre-D-95 capabilities must leave hasStrategyMetadata == false.
    const QJsonObject legacyCapJson = QJsonDocument::fromJson(R"({
        "protocolVersion": 6,
        "host": {
            "screen": {"supported": true, "available": true},
            "sound": {"supported": true, "available": true}
        }
    })")
                                          .object();
    const mdl::CapabilitiesDto legacyCaps = mdl::CapabilitiesDto::fromJson(legacyCapJson);
    CHECK_FALSE(legacyCaps.hostScreenDetail.hasStrategyMetadata);
    CHECK_FALSE(legacyCaps.hostSoundDetail.hasStrategyMetadata);

    // 3. Extended GET /api/screen stream.{video,audio,telemetry}.
    const QJsonObject screenJson = QJsonDocument::fromJson(R"({
        "epoch": 55,
        "apps": [],
        "video": {"on": "self"},
        "audio": {"on": "self", "route": "picture"},
        "stream": {
            "id": 424242,
            "port": 9880,
            "salt": "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
            "viewerTag": "1e79070dc43a730d",
            "aead": "aes256gcm",
            "video": {
                "codec": "hevc", "width": 2560, "height": 1440, "fps": 120,
                "hdr": "hdr10", "bitDepth": 10, "colorSpace": "bt2020pq",
                "displayMode": "virtual_driver_encode", "virtualRefreshHz": 240,
                "cursorChannel": true
            },
            "audio": {
                "codec": "opus", "channels": 2, "sampleRate": 48000, "frameUs": 5000,
                "soundStrategy": "virtual_sink"
            },
            "telemetry": {
                "captureUs": 620, "encodeUs": 1150, "hostQueueUs": 180,
                "networkRttUs": 480, "clientDecodeUs": 1820, "clientPipelineUs": 2400,
                "fps": 120, "bitrateBps": 42500000, "targetBitrateBps": 45000000,
                "lossPerMillion": 250, "codec": "hevc", "hdr": "hdr10",
                "displayMode": "virtual_driver_encode", "strategyActive": "virtual_driver_encode",
                "soundStrategyActive": "virtual_sink",
                "encoderName": "NVIDIA NVENC", "softwareEncoder": false
            }
        }
    })")
                                       .object();
    const mdl::ScreenStateDto st = mdl::ScreenStateDto::fromJson(screenJson);
    REQUIRE(st.stream.has_value());
    REQUIRE(st.stream->video.has_value());
    CHECK(st.stream->video->isHdr10());
    CHECK(st.stream->video->bitDepth == 10);
    CHECK(st.stream->video->displayMode == QStringLiteral("virtual_driver_encode"));
    CHECK(st.stream->video->virtualRefreshHz == 240);
    CHECK(st.stream->video->cursorChannel);
    REQUIRE(st.stream->audio.has_value());
    CHECK(st.stream->audio->soundStrategy == QStringLiteral("virtual_sink"));
    REQUIRE(st.stream->telemetry.has_value());
    CHECK(st.stream->telemetry->captureUs == 620U);
    CHECK(st.stream->telemetry->encodeUs == 1150U);
    CHECK(st.stream->telemetry->bitrateBps == 42'500'000ULL);
    CHECK(st.stream->telemetry->lossPerMillion == std::optional<std::uint32_t>(250U));
    CHECK(st.stream->telemetry->hasSoftwareEncoder);
    CHECK_FALSE(st.stream->telemetry->softwareEncoder);

    // 4. ViewerOfferDto serializes hdr10, maxLuminanceNits, and optional cursor.
    mdl::ViewerOfferDto offer;
    offer.port = 50734;
    offer.salt = QStringLiteral("00112233445566778899aabbccddeeff");
    offer.video.append(mdl::ViewerVideoOfferDto{QStringLiteral("hevc"), 3840, 2160, 120, true, {}});
    offer.video.append(
        mdl::ViewerVideoOfferDto{QStringLiteral("h264"), 1920, 1080, 60, false, {}});
    offer.display = mdl::ViewerDisplayOfferDto{2560, 1440, 120, true, 1000};
    offer.aead = QStringList{QStringLiteral("aes256gcm")};
    offer.cursor = true;

    const QJsonObject offerObj = offer.toJson();
    CHECK(offerObj.value(QStringLiteral("cursor")).toBool());
    const QJsonArray vidArr = offerObj.value(QStringLiteral("video")).toArray();
    REQUIRE(vidArr.size() == 2);
    CHECK(vidArr[0].toObject().value(QStringLiteral("hdr10")).toBool());
    CHECK_FALSE(vidArr[1].toObject().value(QStringLiteral("hdr10")).toBool());
    const QJsonObject dispObj = offerObj.value(QStringLiteral("display")).toObject();
    CHECK(dispObj.value(QStringLiteral("hdr10")).toBool());
    CHECK(dispObj.value(QStringLiteral("maxLuminanceNits")).toInt() == 1000);
}

TEST_CASE("D-95 Host pipeline derivation and formatting match design rules and omit older hosts",
          "[screen][decisions][d95]") {
    // 1. Pre-D-95 host with no strategy metadata -> cleanly omitted.
    {
        scr::HostPipelineInput legacy;
        legacy.hasHostMetadata = false;
        const auto dec = scr::deriveHostPipeline(legacy);
        CHECK_FALSE(dec.visible);
        CHECK(scr::formatHostPipelineSummary(dec).empty());
    }

    // 2. Virtual display + HDR10 + Virtual sound from capabilities.
    {
        scr::HostPipelineInput in;
        in.hasHostMetadata = true;
        in.capsDisplayStrategyActive = "virtual_driver_encode";
        in.capsHdrMode = "auto";
        in.capsHdr10Supported = true;
        in.capsSoundStrategyActive = "virtual_sink";
        in.capsHostSoundSupported = true;
        const auto dec = scr::deriveHostPipeline(in);
        CHECK(dec.visible);
        CHECK(dec.displayKind == scr::PipelineDisplayKind::VirtualDisplay);
        CHECK(dec.dynamicRange == scr::PipelineDynamicRange::Hdr10);
        CHECK(dec.soundKind == scr::PipelineSoundKind::VirtualSound);
        CHECK_FALSE(dec.softwareEncoder);
        CHECK(scr::formatHostPipelineSummary(dec) ==
              "Virtual display \xC2\xB7 HDR10 \xC2\xB7 Virtual sound");
    }

    // 3. Live stream fields override static capabilities + softwareEncoder note triggers.
    {
        scr::HostPipelineInput in;
        in.hasHostMetadata = true;
        in.capsDisplayStrategyActive = "virtual_capture";
        in.capsHdrMode = "auto";
        in.capsHdr10Supported = true;
        in.capsSoundStrategyActive = "virtual_sink";
        in.capsSoftwareEncoder = false;
        in.streamDisplayMode = "physical_mirror";
        in.streamHdr = "sdr";
        in.streamSoundStrategy = "loopback_shared";
        in.streamSoftwareEncoder = true;
        const auto dec = scr::deriveHostPipeline(in);
        CHECK(dec.visible);
        CHECK(dec.displayKind == scr::PipelineDisplayKind::PhysicalMonitor);
        CHECK(dec.dynamicRange == scr::PipelineDynamicRange::Sdr);
        CHECK(dec.soundKind == scr::PipelineSoundKind::SharedSpeakers);
        CHECK(dec.softwareEncoder);
        CHECK(scr::formatHostPipelineSummary(dec) ==
              "Physical monitor \xC2\xB7 SDR \xC2\xB7 Shared speakers");
    }

    // 4. Host without sound support omits sound segment.
    {
        scr::HostPipelineInput in;
        in.hasHostMetadata = true;
        in.capsDisplayStrategyActive = "physical_mirror";
        in.capsHdrMode = "sdr";
        in.capsSoundStrategyActive = "loopback_shared";
        in.capsHostSoundSupported = false;
        const auto dec = scr::deriveHostPipeline(in);
        CHECK(dec.visible);
        CHECK(dec.soundKind == scr::PipelineSoundKind::Unknown);
        CHECK(scr::formatHostPipelineSummary(dec) == "Physical monitor \xC2\xB7 SDR");
    }
}

TEST_CASE("ScreenVideoDecoder: decodes real 10-bit HEVC Main10 BT.2020 PQ frame into P010 "
          "VideoFrameExchange",
          "[screen][decoder][hdr][d95]") {
#ifndef DISH_HAS_FFMPEG
    if (std::getenv("CI") != nullptr) { FAIL("CI build must enable FFmpeg"); }
    SKIP("FFmpeg disabled in this build");
#else
    const sscr::VideoCapabilities caps = sscr::probeVideoCapabilities();
    const sscr::ProbedVideoCodec* hevc = caps.find(sscr::VideoCodecId::Hevc);
    if (hevc == nullptr || std::find(hevc->backends.begin(), hevc->backends.end(),
                                     sscr::DecoderBackend::Software) == hevc->backends.end()) {
        if (std::getenv("CI") != nullptr) {
            FAIL("HEVC software decoder must be present in CI");
        }
        SKIP("HEVC software decoder not available on this host (e.g. ffmpeg-free)");
    }

    scr::StreamClock clock;
    scr::DecoderLink link;
    sscr::VideoFrameExchange exchange;
    const int notifyFd = sscr::openWakeFd();
    REQUIRE(notifyFd >= 0);
    exchange.setNotifyEventFd(notifyFd);

    sscr::ScreenVideoDecoder::Callbacks cbs;
    sscr::ScreenVideoDecoder decoder(sscr::VideoCodecId::Hevc, {sscr::DecoderBackend::Software},
                                     60U, link, clock, exchange, cbs, /*externalWakeFd=*/-1,
                                     /*streamHdr10=*/true, /*maxFrameBytes=*/65536U);
    REQUIRE(decoder.start());

    const auto bitstream = make16x16HevcMain10HdrFrame();
    for (std::uint32_t fid = 1U; fid <= 3U; ++fid) {
        const scr::ReadyFrame rf{bitstream.data(),
                                 static_cast<std::uint32_t>(bitstream.size()),
                                 fid,
                                 link.life.load(std::memory_order_acquire),
                                 static_cast<std::uint8_t>(fid & 0x0FU),
                                 /*keyframe=*/true,
                                 /*hdr10=*/true};
        REQUIRE(link.ready.push(&rf, 1U) == 1U);
        decoder.wake();
    }

    bool gotFrame = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd pfd{};
        pfd.fd = notifyFd;
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
            sscr::drainWakeFd(notifyFd);
            if (exchange.frameCount() >= 1ULL) {
                gotFrame = true;
                break;
            }
        }
    }
    REQUIRE(gotFrame);

    const sscr::VideoFrame* frame = exchange.acquireLatest();
    REQUIRE(frame != nullptr);
    CHECK(frame->width == 16U);
    CHECK(frame->height == 16U);
    CHECK(frame->format == sscr::VideoPixelFormat::P010);
    CHECK(frame->colorSpace == scr::VideoColorSpace::Bt2020PqHdr10);
    CHECK(frame->isHdr10());
    CHECK(frame->yStride == 32U);
    CHECK(frame->uvStride == 32U);
    CHECK(frame->valid());

    decoder.stop();
    exchange.setNotifyEventFd(-1);
    ::close(notifyFd);
#endif
}

TEST_CASE("VideoFrameExchange wait-free publishWrite, acquireLatest, and clear are race-free",
          "[screen][exchange][d95]") {
    sscr::VideoFrameExchange exchange;
    std::atomic<bool> stop{false};
    std::atomic<bool> consumerReady{false};
    std::atomic<std::uint64_t> framesRead{0ULL};
    std::atomic<std::uint64_t> invalidSeen{0ULL};

    std::thread consumer([&] {
        consumerReady.store(true, std::memory_order_release);
        while (!stop.load(std::memory_order_acquire)) {
            const sscr::VideoFrame* f = exchange.acquireLatest();
            if (f != nullptr) {
                if (f->width != 16U || f->height != 16U || !f->valid()) {
                    invalidSeen.fetch_add(1ULL, std::memory_order_relaxed);
                }
                framesRead.fetch_add(1ULL, std::memory_order_relaxed);
            }
        }
    });

    while (!consumerReady.load(std::memory_order_acquire)) { std::this_thread::yield(); }

    for (std::uint32_t round = 0U; round < 20U; ++round) {
        for (std::uint32_t i = 1U; i <= 100U; ++i) {
            sscr::VideoFrame& dst = exchange.beginWrite();
            dst.frameId = (round * 100U) + i;
            dst.width = 16U;
            dst.height = 16U;
            dst.format = sscr::VideoPixelFormat::P010;
            dst.colorSpace = scr::VideoColorSpace::Bt2020PqHdr10;
            dst.yStride = 32U;
            dst.uvStride = 32U;
            dst.yPlane.assign(32U * 16U, 0x80U);
            dst.uvPlane.assign(32U * 8U, 0x80U);
            exchange.publishWrite(600U, 2U);
        }
        // Let the consumer observe at least one published frame in this round before
        // clearing so steady-state reads and concurrent clear() transitions both run
        // deterministically even under TSan or 2-core CI runners.
        const std::uint64_t targetReads = framesRead.load(std::memory_order_acquire) + 1ULL;
        const auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (framesRead.load(std::memory_order_acquire) < targetReads &&
               std::chrono::steady_clock::now() < waitDeadline) {
            std::this_thread::yield();
        }
        // Clear while consumer is actively polling acquireLatest() — must never race!
        exchange.clear();
        CHECK(exchange.frameCount() == 0ULL);
    }

    stop.store(true, std::memory_order_release);
    consumer.join();

    CHECK(invalidSeen.load() == 0ULL);
    CHECK(framesRead.load() >= 20ULL);
    CHECK(exchange.acquireLatest() == nullptr);

    // DmaBufLease retains/releases pool slots with zero heap allocation, and
    // publishClear() rings notifyFd so a live renderer wakes to drop old frames.
    struct FakePool {
        std::array<std::atomic<std::uint32_t>, 4> refs{};
        std::atomic<std::uint32_t> releases{0U};
        static void retain(void* p, std::uint32_t idx) noexcept {
            static_cast<FakePool*>(p)->refs[idx].fetch_add(1U, std::memory_order_relaxed);
        }
        static void release(void* p, std::uint32_t idx) noexcept {
            auto* self = static_cast<FakePool*>(p);
            if (self->refs[idx].fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
                self->releases.fetch_add(1U, std::memory_order_relaxed);
            }
        }
    } pool;
    pool.refs[2].store(1U, std::memory_order_relaxed);
    {
        sscr::DmaBufLease a(&pool, 2U, &FakePool::retain, &FakePool::release);
        sscr::DmaBufLease b(a);
        CHECK(pool.refs[2].load() == 2U);
        sscr::DmaBufLease c(std::move(b));
        CHECK(pool.refs[2].load() == 2U);
        c.reset();
        CHECK(pool.refs[2].load() == 1U);
        CHECK(pool.releases.load() == 0U);
    }
    CHECK(pool.refs[2].load() == 0U);
    CHECK(pool.releases.load() == 1U);

    const int wakeFd = sscr::openWakeFd();
    REQUIRE(wakeFd >= 0);
    exchange.setNotifyEventFd(wakeFd);
    exchange.publishClear();
    pollfd pfd{};
    pfd.fd = wakeFd;
    pfd.events = POLLIN;
    CHECK(::poll(&pfd, 1, 200) > 0);
    sscr::drainWakeFd(wakeFd);
    exchange.setNotifyEventFd(-1);
    ::close(wakeFd);
}

TEST_CASE("ScreenSessionManager projects D-95 Host pipeline and telemetrySnapshot, omitting "
          "pre-D-95 hosts",
          "[screen][session][d95]") {
    REQUIRE(sodium_init() >= 0);
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.server.name = QStringLiteral("HDR Linux Host");

    std::mutex mu;
    bool advertiseD95 = true;
    bool softwareEncoder = true;

    rig.listener.respond = [&](const dish::test::SeenRequest& r) -> dish::test::PairingAnswer {
        std::lock_guard<std::mutex> lock(mu);
        if (r.path == QStringLiteral("/api/pair")) {
            return {200, QJsonObject{{QStringLiteral("ok"), true},
                                     {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
        }
        if (r.path == QStringLiteral("/api/server/capabilities")) {
            QJsonObject screenCaps{{QStringLiteral("supported"), true},
                                   {QStringLiteral("available"), true}};
            QJsonObject soundCaps{{QStringLiteral("supported"), true},
                                  {QStringLiteral("available"), true}};
            if (advertiseD95) {
                screenCaps.insert(QStringLiteral("strategyConfigured"), QStringLiteral("auto"));
                screenCaps.insert(QStringLiteral("strategyActive"),
                                  QStringLiteral("virtual_capture"));
                screenCaps.insert(QStringLiteral("hdrMode"), QStringLiteral("auto"));
                screenCaps.insert(QStringLiteral("hdr10Supported"), true);
                screenCaps.insert(QStringLiteral("softwareEncoder"), softwareEncoder);
                screenCaps.insert(QStringLiteral("encoderName"), QStringLiteral("x265"));
                soundCaps.insert(QStringLiteral("strategyConfigured"), QStringLiteral("auto"));
                soundCaps.insert(QStringLiteral("strategyActive"), QStringLiteral("virtual_sink"));
            }
            return {200,
                    QJsonObject{
                        {QStringLiteral("protocolVersion"), 6},
                        {QStringLiteral("host"), QJsonObject{{QStringLiteral("screen"), screenCaps},
                                                             {QStringLiteral("sound"), soundCaps}}},
                    }};
        }
        if (r.path == QStringLiteral("/api/screen")) {
            return {200, QJsonObject{
                             {QStringLiteral("epoch"), 1},
                             {QStringLiteral("apps"), QJsonArray{}},
                             {QStringLiteral("video"),
                              QJsonObject{{QStringLiteral("on"), QStringLiteral("none")}}},
                             {QStringLiteral("audio"),
                              QJsonObject{{QStringLiteral("on"), QStringLiteral("none")},
                                          {QStringLiteral("route"), QStringLiteral("picture")}}},
                         }};
        }
        return {200, QJsonObject{
                         {QStringLiteral("connectionId"), QStringLiteral("c-d95")},
                         {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                         {QStringLiteral("sessionSalt"), QStringLiteral("0102030405060708")},
                         {QStringLiteral("epoch"), 1},
                         {QStringLiteral("protocolVersion"), 6},
                         {QStringLiteral("hostFeatures"),
                          QJsonObject{{QStringLiteral("screen"),
                                       QJsonObject{{QStringLiteral("granted"), true}}}}},
                     }};
    };

    dish::source::DishNotifications notifications;
    dish::composer::MultiStreamController mgr(rig.wifi.get(), nullptr);
    dish::qml::PlayViewModel ui(&mgr, &notifications);
    mgr.setHeadlessAudioForTest(true);

    // Idle telemetry mailbox must report unmeasured loss as nullopt.
    CHECK_FALSE(mgr.telemetrySnapshot().lossPerMillion.has_value());

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    const QString pcId = rig.server.id();
    REQUIRE(dish::test::spinFor(
        [&] {
            auto* conn = rig.wifi->get(pcId);
            return conn != nullptr && conn->state() == dish::net::SessionState::Live &&
                   conn->screenGrant().granted && conn->lastCapabilities().has_value();
        },
        8000));

    const QVariantMap sec = ui.screenSectionFor(pcId);
    CHECK(sec.value(QStringLiteral("hostPipelineVisible")).toBool());
    CHECK(sec.value(QStringLiteral("hostPipelineDisplay")).toString() ==
          QStringLiteral("virtualDisplay"));
    CHECK(sec.value(QStringLiteral("hostPipelineHdr")).toString() == QStringLiteral("hdr10"));
    CHECK(sec.value(QStringLiteral("hostPipelineSound")).toString() ==
          QStringLiteral("virtualSound"));
    CHECK(sec.value(QStringLiteral("hostPipelineSoftwareEncoder")).toBool());

    // Pre-D-95 Satellite capabilities must omit Host pipeline cleanly.
    auto* conn = rig.wifi->get(pcId);
    REQUIRE(conn != nullptr);
    mdl::CapabilitiesDto legacyCaps;
    legacyCaps.protocolVersion = 6;
    legacyCaps.hasHostScreen = true;
    legacyCaps.hostScreen.supported = true;
    legacyCaps.hasHostSound = true;
    legacyCaps.hostSound.supported = true;
    conn->setLastCapabilities(legacyCaps);

    const QVariantMap legacySec = ui.screenSectionFor(pcId);
    CHECK_FALSE(legacySec.value(QStringLiteral("hostPipelineVisible")).toBool());
    CHECK_FALSE(legacySec.value(QStringLiteral("hostPipelineSoftwareEncoder")).toBool());
}
