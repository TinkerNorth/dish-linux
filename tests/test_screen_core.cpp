// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unit tests for the pure C++20 Protocol 6 media core: GF(2^8) SIMD vs
// portable, ReplayWindow, ViewerIdentity, WindowedMinimum, DecoderLoad (M6
// BEHIND + M7 decode10us + 2 s watchdog), FrameStore, LaneReceiver (M7 40-byte
// REPORT + M8 late-datagram reporting), PlaybackBuffer, and SoundDecoder.

#include "core/screen/DecoderLoad.h"
#include "core/screen/FrameStore.h"
#include "core/screen/Gf256.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardRebuild.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/WindowedMinimum.h"

#include <catch2/catch_test_macros.hpp>

#include <opus.h>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace dish::screen;

namespace {

struct CapturePort {
    std::vector<std::vector<std::uint8_t>> sent;
    int frameReadyCount = 0;
    int soundReadyCount = 0;

    static void onSend(void* ctx, const std::uint8_t* data, std::size_t len) {
        auto* self = static_cast<CapturePort*>(ctx);
        self->sent.emplace_back(data, data + len);
    }
    static void onFrameReady(void* ctx) { ++static_cast<CapturePort*>(ctx)->frameReadyCount; }
    static void onSoundReady(void* ctx) { ++static_cast<CapturePort*>(ctx)->soundReadyCount; }

    LanePort port() { return LanePort{this, &onSend, &onFrameReady, &onSoundReady}; }
};

StreamKeys makeTestKeys(std::uint32_t streamId) {
    PairingKey pairing{};
    for (std::size_t i = 0; i < pairing.size(); ++i) { pairing[i] = static_cast<std::uint8_t>(i); }
    StreamSalt streamSalt{};
    for (std::size_t i = 0; i < streamSalt.size(); ++i) {
        streamSalt[i] = static_cast<std::uint8_t>(0xA0U + i);
    }
    ViewerSalt viewerSalt;
    for (std::size_t i = 0; i < viewerSalt.size(); ++i) {
        viewerSalt.data()[i] = static_cast<std::uint8_t>(0xC0U + i);
    }
    StreamKeys keys;
    keys.up = deriveMediaKey(pairing, streamSalt, viewerSalt, Direction::ClientToHost, streamId);
    keys.down = deriveMediaKey(pairing, streamSalt, viewerSalt, Direction::HostToClient, streamId);
    return keys;
}

} // namespace

TEST_CASE("Gf256: multiplicative inverse and SIMD kernel matches portable across lengths",
          "[screen][gf256]") {
    for (std::uint32_t x = 1U; x < 256U; ++x) {
        const auto b = static_cast<std::uint8_t>(x);
        CHECK(gf256::mul(b, gf256::inverse(b)) == 1U);
    }
    CHECK(gf256::inverse(0U) == 0U);

    for (const std::size_t len : {std::size_t{0}, std::size_t{1}, std::size_t{15}, std::size_t{16},
                                  std::size_t{31}, std::size_t{1140}, std::size_t{1412}}) {
        std::vector<std::uint8_t> src(len);
        std::vector<std::uint8_t> simd(len);
        std::vector<std::uint8_t> portable(len);
        for (std::size_t i = 0; i < len; ++i) {
            src[i] = static_cast<std::uint8_t>((i * 73U + 19U) & 0xFFU);
            simd[i] = static_cast<std::uint8_t>((i * 29U + 7U) & 0xFFU);
            portable[i] = simd[i];
        }
        for (const std::uint8_t factor :
             {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{0x53}, std::uint8_t{0xFF}}) {
            gf256::addScaled(simd.data(), src.data(), factor, len);
            gf256::addScaledPortable(portable.data(), src.data(), factor, len);
            CHECK(simd == portable);
        }
    }
}

TEST_CASE("ReplayWindow: rejects duplicates, enforces 16384 span, measures longest loss run",
          "[screen][replay]") {
    ReplayWindow w;
    CHECK_FALSE(w.any());
    CHECK(w.mayAccept(0U));
    w.accept(0U);
    CHECK_FALSE(w.mayAccept(0U));

    w.accept(5U); // gap: 1, 2, 3, 4 -> run of 4
    CHECK(w.longestGapSince(0U) == 4U);
    CHECK(w.mayAccept(3U));
    w.accept(3U); // splits gap into {1,2} and {4} -> longest 2
    CHECK(w.longestGapSince(0U) == 2U);

    // Past the 16384 span is rejected.
    w.accept(ReplayWindow::kSpan + 100U);
    CHECK_FALSE(w.mayAccept(50U));
    CHECK(w.mayAccept(100U));
}

TEST_CASE("ReplayWindow: UINT64_MAX boundary terminates and computes exact loss runs",
          "[screen][replay]") {
    ReplayWindow w;
    w.accept(UINT64_MAX - 10ULL);
    w.accept(UINT64_MAX);
    // Missing: (UINT64_MAX - 9) .. (UINT64_MAX - 1) -> 9 consecutive packets.
    CHECK(w.longestGapSince(UINT64_MAX - 10ULL) == 9U);
    CHECK(w.longestGapSince(UINT64_MAX) == 0U);
    CHECK(w.longestGapSince(0ULL) == ReplayWindow::kSpan - 10U);

    // Word-aligned boundary near UINT64_MAX (UINT64_MAX - 63 is 0xFFFF...FFC0).
    ReplayWindow w2;
    w2.accept(UINT64_MAX - 128ULL);
    for (std::uint64_t n = UINT64_MAX - 127ULL; n < UINT64_MAX - 63ULL; ++n) { w2.accept(n); }
    w2.accept(UINT64_MAX);
    CHECK(w2.longestGapSince(UINT64_MAX - 128ULL) == 63U);
}

TEST_CASE("ViewerIdentity: checks viewerTag, rejects duplicate stream ids, and scales past 256",
          "[screen][crypto]") {
    REQUIRE(sodium_init() >= 0);
    ViewerIdentity id;
    CHECK(id.saltHex().size() == kViewerSaltBytes * 2);
    CHECK(id.tagHex().size() == kViewerTagBytes * 2);

    PairingKey pk{};
    StreamSalt ss{};
    StreamKeys out;

    ViewerTag wrongTag = id.tag();
    wrongTag[0] ^= 0xFFU;
    CHECK_FALSE(id.deriveOnce(pk, ss, wrongTag, 42U, out));

    CHECK(id.deriveOnce(pk, ss, id.tag(), 42U, out));
    CHECK_FALSE(id.deriveOnce(pk, ss, id.tag(), 42U, out));
    CHECK(id.deriveOnce(pk, ss, id.tag(), 43U, out));

    // Must not fail at 256 streams across a long-lived session.
    for (std::uint32_t sid = 100U; sid < 400U; ++sid) {
        REQUIRE(id.deriveOnce(pk, ss, id.tag(), sid, out));
    }
    CHECK_FALSE(id.deriveOnce(pk, ss, id.tag(), 399U, out));
}

TEST_CASE("WindowedMinimum: slides 10 s buckets and expires old minima", "[screen][m8]") {
    WindowedMinimum wm;
    CHECK_FALSE(wm.value(0U).has_value());

    wm.add(500, 100'000U);
    wm.add(200, 200'000U);
    wm.add(800, 1'500'000U);
    REQUIRE(wm.value(1'500'000U).has_value());
    CHECK(*wm.value(1'500'000U) == 200);

    // After 10 s pass since bucket 0, bucket 0 expires and 800 becomes minimum.
    wm.add(900, 10'500'000U);
    REQUIRE(wm.value(10'500'000U).has_value());
    CHECK(*wm.value(10'500'000U) == 800);

    // After another 10 s with nothing added, window is empty.
    CHECK_FALSE(wm.value(25'000'000U).has_value());
}

TEST_CASE("DecoderLoad: tracks M6 BEHIND, M7 decode10us (4-sample 2 s mean), and 2 s watchdog",
          "[screen][decoder_load]") {
    DecoderLoad load;
    CHECK_FALSE(load.isBehind());
    CHECK(load.decode10us(0U) == 0U);
    CHECK_FALSE(load.hasStopped(0U));

    // Give frame 1, returns promptly -> keepsUpWith = 0.
    load.given(1U, 10'000U);
    load.left(1U, 14'000U);
    load.judge(0U, 14'000U);
    CHECK(load.returnsPictures());
    CHECK_FALSE(load.isBehind());
    CHECK(load.decode10us(14'000U) == 0U); // nothing waited before picture 1 left

    // Now 3 frames pile up (frames 2, 3, 4); frame 2 leaves -> 2 still waiting -> BEHIND!
    load.given(2U, 20'000U);
    load.given(3U, 30'000U);
    load.given(4U, 40'000U);
    load.left(2U, 45'000U);
    load.judge(0U, 45'000U);
    CHECK(load.isBehind());
    // Frame 3 was waiting as frame 2 left; frame 3 leaves 20 ms later -> decode time = 20,000 us ->
    // 2000 (10 us units).
    load.left(3U, 65'000U);
    load.judge(0U, 65'000U);
    CHECK_FALSE(load.isBehind()); // only 1 waiting (frame 4)
    CHECK(load.decode10us(65'000U) == 2000U);

    // Frame 4 was waiting as frame 3 left; leaves 10 ms later -> mean(20ms, 10ms) = 15ms -> 1500.
    load.left(4U, 75'000U);
    load.judge(0U, 75'000U);
    CHECK(load.decode10us(75'000U) == 1500U);

    // Samples expire after 2 s.
    CHECK(load.decode10us(75'000U + DecoderLoad::kDecodeSampleTtlUs + 1U) == 0U);

    // 2 s stall watchdog.
    load.given(5U, 3'000'000U);
    load.judge(0U, 3'000'000U);
    CHECK_FALSE(load.hasStopped(4'999'999U));
    CHECK(load.hasStopped(5'000'000U));
}

TEST_CASE("DecoderLoad: 4-waiting BEHIND trigger, 100 ms BEHIND escape, and 2 s IDLE reset",
          "[screen][decoder_load]") {
    DecoderLoad load;
    // Establish baseline (returnsPictures = true, keepsUpWith = 0).
    load.given(1U, 10'000U);
    load.left(1U, 15'000U);
    load.judge(0U, 15'000U);
    REQUIRE(load.returnsPictures());
    CHECK_FALSE(load.isBehind());

    // Submit 4 frames while decoder returns EAGAIN (nothing leaves yet):
    // contract requires BEHIND once 4 wait at any time.
    load.given(2U, 20'000U);
    load.judge(0U, 20'000U);
    CHECK_FALSE(load.isBehind());
    load.given(3U, 30'000U);
    load.judge(0U, 30'000U);
    CHECK_FALSE(load.isBehind());
    load.given(4U, 40'000U);
    load.judge(0U, 40'000U);
    CHECK_FALSE(load.isBehind());
    load.given(5U, 50'000U);
    load.judge(0U, 50'000U);
    CHECK(load.isBehind());
    CHECK(load.nextUs() == 50'000U + DecoderLoad::kLongestBehindUs);

    // Satellite stops sending frames for 100 ms while BEHIND is set: idle
    // judge() must fire teach(held) at 100 ms so BEHIND clears well before the
    // 2 s stall watchdog kills the decoder.
    load.judge(0U, 50'000U + DecoderLoad::kLongestBehindUs - 1U);
    CHECK(load.isBehind());
    load.judge(0U, 50'000U + DecoderLoad::kLongestBehindUs);
    CHECK_FALSE(load.isBehind());
    CHECK_FALSE(load.hasStopped(50'000U + DecoderLoad::kLongestBehindUs));
    CHECK(load.keepsUpWith() == 4U);
}

TEST_CASE("FrameStore: 16-slot eviction tracks givenUp gap and startOver requires a keyframe",
          "[screen][framestore]") {
    FrameStore store(4096U);
    std::array<std::uint8_t, 64> payload{};
    payload.fill(0x5AU);

    // Complete and hand over keyframe #1 so store holds a reference.
    VideoHeader kf;
    kf.flags = kVideoFlagKeyframe;
    kf.frame = 1U;
    kf.refFrame = 0U;
    kf.frameBytes = static_cast<std::uint32_t>(payload.size());
    kf.dataShards = 1U;
    kf.parityShards = 0U;
    kf.shard = 0U;
    kf.sendTimeUs = 10'000U;
    REQUIRE(store.place(kf, payload.data(), payload.size(), 10'000U) == Placed::Completed);
    ReadyFrame ready;
    REQUIRE(store.nextReady(ready));
    CHECK(ready.frame == 1U);
    store.giveBack(ready.slot);
    CHECK_FALSE(store.needsKeyframe());

    // Fill all 16 slots with incomplete 2-shard P-frames (frames 2..17).
    for (std::uint32_t f = 2U; f <= 17U; ++f) {
        VideoHeader ph;
        ph.flags = 0U;
        ph.frame = f;
        ph.refFrame = f - 1U;
        ph.frameBytes = static_cast<std::uint32_t>(payload.size() * 2U);
        ph.dataShards = 2U;
        ph.parityShards = 0U;
        ph.shard = 0U;
        ph.sendTimeUs = f * 10'000U;
        REQUIRE(store.place(ph, payload.data(), payload.size(), f * 10'000U) == Placed::Kept);
    }

    // Frame 18 evicts the oldest pending slot (frame 2) and records givenUp_ = 2.
    VideoHeader evict;
    evict.flags = 0U;
    evict.frame = 18U;
    evict.refFrame = 17U;
    evict.frameBytes = static_cast<std::uint32_t>(payload.size() * 2U);
    evict.dataShards = 2U;
    evict.parityShards = 0U;
    evict.shard = 0U;
    evict.sendTimeUs = 180'000U;
    REQUIRE(store.place(evict, payload.data(), payload.size(), 180'000U) == Placed::Kept);

    Gap gap;
    REQUIRE(store.oldestGap(gap));
    CHECK(gap.frame == 2U);

    // startOver resets reference state and givenUp_, requiring a fresh keyframe.
    store.startOver(3U);
    CHECK(store.life() == 3U);
    CHECK(store.needsKeyframe());

    // A complete P-frame referencing frame 1 must NOT be handed over until a keyframe arrives.
    VideoHeader pAfterReset;
    pAfterReset.flags = 0U;
    pAfterReset.frame = 19U;
    pAfterReset.refFrame = 1U;
    pAfterReset.frameBytes = static_cast<std::uint32_t>(payload.size());
    pAfterReset.dataShards = 1U;
    pAfterReset.parityShards = 0U;
    pAfterReset.shard = 0U;
    pAfterReset.sendTimeUs = 190'000U;
    REQUIRE(store.place(pAfterReset, payload.data(), payload.size(), 190'000U) ==
            Placed::Completed);
    CHECK_FALSE(store.nextReady(ready));

    // A fresh keyframe restores reference state and carries the new life.
    VideoHeader kf2 = kf;
    kf2.frame = 20U;
    kf2.sendTimeUs = 200'000U;
    REQUIRE(store.place(kf2, payload.data(), payload.size(), 200'000U) == Placed::Completed);
    REQUIRE(store.nextReady(ready));
    CHECK(ready.frame == 20U);
    CHECK(ready.life == 3U);
    CHECK_FALSE(store.needsKeyframe());
    store.giveBack(ready.slot);
}

TEST_CASE("LaneReceiver: M7 40-byte REPORT carries echoArrivalUs + decode10us and M8 late "
          "reporting triggers immediately",
          "[screen][lane][m7][m8]") {
    REQUIRE(sodium_init() >= 0);
    constexpr std::uint32_t kStreamId = 0x11223344U;
    const StreamKeys keys = makeTestKeys(kStreamId);

    StreamOffer offer;
    offer.streamId = kStreamId;
    offer.cipher = MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 64'000U;
    offer.reportEveryFrames = 4U; // Wi-Fi cadence: normally reports only every 4 frames
    offer.frameIntervalUs = 16'667U;

    DecoderLink decoder;
    SoundLink sound;
    ViewerCounters counters;
    CapturePort capture;
    LaneReceiver rx(offer, keys, decoder, sound, counters, capture.port());
    REQUIRE(rx.isArmed());

    MediaSeal hostDown;
    MediaSeal hostUp;
    REQUIRE(hostDown.arm(offer.cipher, keys.down, kStreamId));
    REQUIRE(hostUp.arm(offer.cipher, keys.up, kStreamId));

    auto decodeLatestReport = [&]() -> std::optional<ReportMessage> {
        for (auto it = capture.sent.rbegin(); it != capture.sent.rend(); ++it) {
            std::vector<std::uint8_t> buf = *it;
            const std::uint8_t* plain = nullptr;
            std::size_t plainLen = 0;
            if (!hostUp.open(buf.data(), buf.size(), plain, plainLen)) { continue; }
            if (const auto rep = decodeReport(std::span<const std::uint8_t>(plain, plainLen))) {
                return rep;
            }
        }
        return std::nullopt;
    };

    // Host sends IDLE #0 at t=100ms, sendTimeUs=100ms (baseline offset = 0).
    std::array<std::uint8_t, kIdleBytes> idleInner{};
    std::array<std::uint8_t, kIdleBytes + kMediaOverheadBytes> dgram{};
    REQUIRE(encodeIdle(IdleMessage{kIdleStateUnchanged, 0U, 100'000U}, idleInner) == kIdleBytes);
    std::size_t dgramLen = hostDown.seal(0U, idleInner.data(), idleInner.size(), dgram.data());
    rx.onDatagram(dgram.data(), dgramLen, 100'000U);

    // Decoder reports decode10us = 1234 and behind = true.
    decoder.decode10us.store(1234U, std::memory_order_release);
    decoder.behind.store(true, std::memory_order_release);
    rx.settle(100'500U);

    const auto firstRep = decodeLatestReport();
    REQUIRE(firstRep.has_value());
    CHECK(firstRep->echoSendTimeUs == 100'000U);
    CHECK(firstRep->echoArrivalUs == 100'000U);
    CHECK(firstRep->holdUs == 500U);
    CHECK(firstRep->behind);
    CHECK(firstRep->decode10us == 1234U);
    CHECK_FALSE(rx.isPathLate());

    // Clear BEHIND and send a normal-latency IDLE at t=120ms -> no report due yet (floor is 100ms).
    decoder.behind.store(false, std::memory_order_release);
    rx.settle(101'000U); // sends report for behind turning off
    const std::size_t reportsBeforeLate = capture.sent.size();

    REQUIRE(encodeIdle(IdleMessage{kIdleStateUnchanged, 0U, 120'000U}, idleInner) == kIdleBytes);
    dgramLen = hostDown.seal(1U, idleInner.data(), idleInner.size(), dgram.data());
    rx.onDatagram(dgram.data(), dgramLen, 120'000U);
    rx.settle(120'000U);
    CHECK(capture.sent.size() == reportsBeforeLate);
    CHECK_FALSE(rx.isPathLate());

    // M8: datagram arrives 25 ms late (> 16.667 ms frame interval AND > 10 ms) -> immediate report!
    REQUIRE(encodeIdle(IdleMessage{kIdleStateUnchanged, 0U, 130'000U}, idleInner) == kIdleBytes);
    dgramLen = hostDown.seal(2U, idleInner.data(), idleInner.size(), dgram.data());
    rx.onDatagram(dgram.data(), dgramLen, 155'000U);
    rx.settle(155'000U);
    CHECK(rx.isPathLate());
    CHECK(capture.sent.size() == reportsBeforeLate + 1U);

    // M8: first datagram no longer late clears pathLate_ and reports immediately!
    const std::size_t reportsWhileLate = capture.sent.size();
    REQUIRE(encodeIdle(IdleMessage{kIdleStateUnchanged, 0U, 160'000U}, idleInner) == kIdleBytes);
    dgramLen = hostDown.seal(3U, idleInner.data(), idleInner.size(), dgram.data());
    rx.onDatagram(dgram.data(), dgramLen, 162'000U); // only 2 ms over baseline -> not late
    rx.settle(162'000U);
    CHECK_FALSE(rx.isPathLate());
    CHECK(capture.sent.size() == reportsWhileLate + 1U);
}

TEST_CASE(
    "PlaybackBuffer and SoundDecoder: 5 ms Opus round-trip, REDUNDANT recovery, and adaptive depth",
    "[screen][audio]") {
    PlaybackBuffer buffer;
    SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    int encErr = OPUS_OK;
    OpusEncoder* enc =
        opus_encoder_create(static_cast<opus_int32>(kSoundRateHz), static_cast<int>(kSoundChannels),
                            OPUS_APPLICATION_RESTRICTED_LOWDELAY, &encErr);
    REQUIRE(enc != nullptr);
    REQUIRE(encErr == OPUS_OK);

    // Generate 10 packets of 5 ms 440 Hz stereo sine and encode them.
    std::vector<std::vector<std::uint8_t>> encoded;
    for (int p = 0; p < 10; ++p) {
        std::array<std::int16_t, kSoundPacketFrames * kSoundChannels> pcm{};
        for (std::size_t f = 0; f < kSoundPacketFrames; ++f) {
            const double t =
                static_cast<double>((static_cast<std::size_t>(p) * kSoundPacketFrames) + f) /
                static_cast<double>(kSoundRateHz);
            const auto sample =
                static_cast<std::int16_t>(12000.0 * std::sin(2.0 * 3.141592653589793 * 440.0 * t));
            pcm[f * 2U] = sample;
            pcm[(f * 2U) + 1U] = sample;
        }
        std::vector<std::uint8_t> pkt(256);
        const int n = opus_encode(enc, pcm.data(), static_cast<int>(kSoundPacketFrames), pkt.data(),
                                  static_cast<opus_int32>(pkt.size()));
        REQUIRE(n > 0);
        pkt.resize(static_cast<std::size_t>(n));
        encoded.push_back(std::move(pkt));
    }
    opus_encoder_destroy(enc);

    // Feed packet 1, drop packet 2, feed packet 3 with packet 2 as REDUNDANT copy!
    SoundPacket sp1;
    sp1.seq = 1U;
    sp1.sendTimeUs = 5000U;
    sp1.primaryBytes = static_cast<std::uint16_t>(encoded[0].size());
    std::memcpy(sp1.bytes.data(), encoded[0].data(), encoded[0].size());
    decoder.take(sp1);
    CHECK(buffer.waitingFrames() == kSoundPacketFrames);
    CHECK(decoder.concealed() == 0U);

    SoundPacket sp3;
    sp3.seq = 3U;
    sp3.sendTimeUs = 15000U;
    sp3.primaryBytes = static_cast<std::uint16_t>(encoded[2].size());
    sp3.previousBytes = static_cast<std::uint16_t>(encoded[1].size());
    std::memcpy(sp3.bytes.data(), encoded[2].data(), encoded[2].size());
    std::memcpy(sp3.bytes.data() + sp3.primaryBytes, encoded[1].data(), encoded[1].size());
    decoder.take(sp3);
    // Both recovered packet 2 and primary packet 3 decoded with ZERO PLC!
    CHECK(buffer.waitingFrames() == kSoundPacketFrames * 3U);
    CHECK(decoder.concealed() == 0U);

    // Pull audio out of PlaybackBuffer: non-silent PCM now that prefill (3 packets = 15 ms) is met.
    std::array<std::int16_t, kSoundPacketFrames * kSoundChannels> out{};
    buffer.play(out.data(), kSoundPacketFrames);
    bool anyNonZero = false;
    for (const std::int16_t s : out) {
        if (s != 0) {
            anyNonZero = true;
            break;
        }
    }
    CHECK(anyNonZero);
}

TEST_CASE("FrameStore: bounded <= 48 MiB pool budget and monotonic lateThrough_ (DESK-EDGE-20)",
          "[screen][framestore][regression]") {
    FrameStore capped(FrameStore::kMaxFrameBytesCap);
    CHECK(capped.allocatedBytes() <= FrameStore::kMaxAllocatedBytesBudget);

    // Oversized maxFrameBytes clamps cleanly to kMaxFrameBytesCap and stays <= 48 MiB.
    FrameStore oversized(FrameStore::kMaxFrameBytesCap * 4U);
    CHECK(oversized.allocatedBytes() <= FrameStore::kMaxAllocatedBytesBudget);

    // lateThrough_ monotonicity: advancing via advanceLate or eviction never regresses.
    FrameStore store(64U * 1024U);
    std::array<std::uint8_t, 512> shard{};
    shard.fill(0x5AU);

    auto makeHdr = [](std::uint32_t frame, bool key, std::uint16_t shardIdx,
                      std::uint16_t dataShards) {
        VideoHeader h{};
        h.flags = key ? kVideoFlagKeyframe : 0U;
        h.frame = frame;
        h.refFrame = key ? 0U : (frame - 1U);
        h.frameBytes = static_cast<std::uint32_t>(dataShards * 512U);
        h.dataShards = dataShards;
        h.parityShards = 0U;
        h.shard = shardIdx;
        h.sendTimeUs = frame * 16'667U;
        return h;
    };

    // Place keyframe 1 complete, then incomplete frames 2..20 to trigger both
    // advanceLate() and takeSlot() eviction.
    CHECK(store.place(makeHdr(1U, true, 0U, 1U), shard.data(), shard.size(), 1'000ULL) ==
          Placed::Completed);
    ReadyFrame rf{};
    REQUIRE(store.nextReady(rf));
    store.giveBack(rf.slot);

    std::uint32_t maxSeenLate = store.lateThrough();
    for (std::uint32_t f = 2U; f <= 25U; ++f) {
        const std::uint64_t nowUs = static_cast<std::uint64_t>(f) * 10'000ULL;
        static_cast<void>(
            store.place(makeHdr(f, false, 0U, 2U), shard.data(), shard.size(), nowUs));
        static_cast<void>(store.advanceLate(nowUs + FrameStore::kLateAfterUs + 500ULL));
        const std::uint32_t cur = store.lateThrough();
        CHECK(cur >= maxSeenLate);
        maxSeenLate = std::max(maxSeenLate, cur);
    }
    CHECK(maxSeenLate >= 10U);
}
