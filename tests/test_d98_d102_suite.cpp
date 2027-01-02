// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Comprehensive verification suite covering D-98 through D-102:
//   - GF(2^8) SIMD & XOR fast-path parity arithmetic
//   - Adaptive PI audio drift resampler + 5.1/7.1 surround + PCM16 decode
//   - Protocol 7 collision-free opcodes (0x0016 v7, 0x0019..0x0020) & ScreenWire v7
//   - Desktop input map & Controller Virtual Mouse
//   - Clean-room Moonlight RTP video/audio RS FEC & AES-128-GCM/CBC, extended
//     ENet control packets, vendor detection, & LAN host deduplication
//   - SteamOS / Handheld mode, expanded built-in pads, GamepadNavBridge chords,
//     Steam shortcuts.vdf binary round-trip, Wake-on-LAN, & Stream Quick Settings

#include "Network/ConnectionStore.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnectionManager.h"
#include "core/input/DesktopInputMap.h"
#include "core/input/VirtualMouseController.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightRtp.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightWire.h"
#include "source/moonlight/MoonlightXmlParser.h"
#include "core/net/WakeOnLan.h"
#include "core/reducer/HandheldEnvironment.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/HostDedup.h"
#include "core/screen/Gf256.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/screen/ViewerLink.h"
#include "core/Bits.h"
#include "core/steam/SteamShortcutVdf.h"
#include "repository/MoonlightHostRepository.h"
#include "source/input/GamepadNavBridge.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/screen/GStreamerHwDecoder.h"
#include "source/screen/ScreenMediaSocket.h"
#include "composer/MultiStreamController.h"
#include "qml/PlayViewModel.h"
#include "source/screen/VideoFrameSurface.h"

#include <QSettings>
#include <QTemporaryDir>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <openssl/evp.h>

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

std::vector<std::uint8_t> makeBytes(std::size_t n, std::uint8_t seed) {
    std::vector<std::uint8_t> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<std::uint8_t>((i * 73U + seed * 19U + 7U) & 0xFFU);
    }
    return out;
}

} // namespace

TEST_CASE("GF(2^8) addScaled matches scalar mul across all SIMD tail sizes and XOR fast path",
          "[screen][gf256][d101]") {
    using namespace dish::screen::gf256;
    const std::array<std::size_t, 12> sizes = {0, 1, 7, 15, 16, 17, 31, 32, 33, 64, 127, 1400};
    const std::array<std::uint8_t, 5> factors = {0x00U, 0x01U, 0x02U, 0x5AU, 0xF3U};

    for (const std::size_t n : sizes) {
        const auto src = makeBytes(n, 11U);
        const auto initial = makeBytes(n, 29U);
        for (const std::uint8_t factor : factors) {
            std::vector<std::uint8_t> actual = initial;
            std::vector<std::uint8_t> expected = initial;
            for (std::size_t i = 0; i < n; ++i) {
                expected[i] = static_cast<std::uint8_t>(expected[i] ^ mul(src[i], factor));
            }
            addScaled(actual.data(), src.data(), factor, n);
            CHECK(actual == expected);
        }
    }
}

TEST_CASE("PlaybackBuffer PI adaptive drift resampler adjusts smoothly within [0.995, 1.005]",
          "[screen][audio][d101]") {
    using namespace dish::screen;
    PlaybackBuffer buf(6U); // 5.1 surround
    REQUIRE(buf.channels() == 6U);

    // Push 12 frames of 240 samples (60 ms, well above 9 ms target -> ratio > 1.0)
    std::vector<std::int16_t> chunk(kSoundPacketFrames * 6U, 1000);
    for (int i = 0; i < 12; ++i) { buf.add(chunk.data(), kSoundPacketFrames); }

    std::vector<std::int16_t> out(kSoundPacketFrames * 6U, 0);
    for (int i = 0; i < 4; ++i) { buf.play(out.data(), kSoundPacketFrames); }
    CHECK(buf.currentDriftRatio() > 1.0);
    CHECK(buf.currentDriftRatio() <= 1.005);
    CHECK(out[0] != 0);

    // Clear and fill low -> ratio stays within [0.995, 1.005]
    buf.clear();
    buf.add(chunk.data(), kSoundPacketFrames);
    buf.add(chunk.data(), kSoundPacketFrames);
    buf.play(out.data(), kSoundPacketFrames);
    CHECK(buf.currentDriftRatio() >= 0.995);
    CHECK(buf.currentDriftRatio() <= 1.005);
}

TEST_CASE("SoundDecoder supports 5.1/7.1 Opus Multistream, channel remap, and PCM16 bypass",
          "[screen][audio][d101]") {
    using namespace dish::screen;
    // Stereo PCM16 bypass via SoundPacket (240 frames * 2 ch * 2B = 960B <= kMaxSoundPacketBytes).
    PlaybackBuffer buf2(2U);
    SoundDecoder dec2(buf2, 2U);
    REQUIRE(dec2.isReady());
    REQUIRE(dec2.channels() == 2U);

    SoundPacket pkt{};
    pkt.seq = 1U;
    pkt.pcm16 = true;
    pkt.primaryBytes = static_cast<std::uint16_t>(kSoundPacketFrames * 2U * sizeof(std::int16_t));
    for (std::size_t i = 0; i < kSoundPacketFrames * 2U; ++i) {
        const auto s = static_cast<std::int16_t>((i % 300U) * 10U);
        std::memcpy(pkt.bytes.data() + (i * sizeof(std::int16_t)), &s, sizeof(s));
    }
    dec2.take(pkt);
    CHECK(buf2.waitingFrames() == kSoundPacketFrames);

    // 5.1 & 7.1 Opus Multistream decoders initialize cleanly
    PlaybackBuffer buf6(6U);
    SoundDecoder dec6(buf6, 6U);
    CHECK(dec6.channels() == 6U);
    CHECK(dec6.isReady());

    PlaybackBuffer buf8(8U);
    SoundDecoder dec8(buf8, 8U);
    CHECK(dec8.channels() == 8U);
    CHECK(dec8.isReady());

    // Vorbis -> OS surround channel remapping verification
    std::array<std::int16_t, 6> ch6{1, 2, 3, 4, 5, 6}; // FL, FC, FR, RL, RR, LFE
    remapVorbisSurroundToOsOrder(ch6.data(), 1U, 6U);
    CHECK(ch6 == std::array<std::int16_t, 6>{1, 3, 2, 6, 4, 5}); // FL, FR, FC, LFE, RL, RR

    std::array<std::int16_t, 8> ch8{1, 2, 3, 4, 5, 6, 7, 8}; // FL, FC, FR, SL, SR, RL, RR, LFE
    remapVorbisSurroundToOsOrder(ch8.data(), 1U, 8U);
    CHECK(ch8 == std::array<std::int16_t, 8>{1, 3, 2, 8, 6, 7, 4, 5});
}

TEST_CASE("ScreenWire v7 video/audio flags and 13B standard cursor shape round-trip",
          "[screen][wire][d99]") {
    using namespace dish::screen;

    CursorMessage cur{};
    cur.visible = true;
    cur.x = 640;
    cur.y = 360;
    cur.shapeGen = 42;
    cur.standardShape = true;
    cur.standardShapeId = kCursorStandardIBeam;

    std::array<std::uint8_t, 32> wire{};
    const std::size_t len = encodeCursor(cur, wire);
    REQUIRE(len == 13U);

    const auto decoded = decodeCursor(std::span<const std::uint8_t>(wire.data(), len));
    REQUIRE(decoded.has_value());
    CHECK(decoded->visible);
    CHECK(decoded->x == 640);
    CHECK(decoded->y == 360);
    CHECK(decoded->shapeGen == 42);
    CHECK(decoded->standardShape);
    CHECK(decoded->standardShapeId == kCursorStandardIBeam);

    // Protocol 7 media flags match contract bits
    CHECK(kVideoFlagChroma444 == 0x08U);
    CHECK(kVideoFlagFecGf16 == 0x10U);
    CHECK(kAudioFlagPcm16 == 0x02U);
    CHECK(kCursorFlagStandardShape == 0x04U);
}

TEST_CASE("Protocol 7 collision-free opcodes and 24B v7 pointer / desktop input encode/decode",
          "[protocol][v7][d99]") {
    namespace proto = dish::proto;
    using dish::net::SatelliteClient;

    CHECK(proto::kProtocolVersion == 8);
    CHECK(proto::kMsgScreenState == 0x0018); // MUST remain 0x0018!
    CHECK(proto::kMsgKeyboard == 0x0019);
    CHECK(proto::kMsgText == 0x001A);
    CHECK(proto::kMsgPointerAbs == 0x001B);
    CHECK(proto::kMsgPointerRel == 0x001C);
    CHECK(proto::kMsgTouch == 0x001D);
    CHECK(proto::kMsgPen == 0x001E);
    CHECK(proto::kMsgClipboard == 0x001F);
    CHECK(proto::kMsgSessionMode == 0x0020);

    // 24B v7 pointer carries scrollH + eventTimeUs
    dish::reducer::TouchpadForward tp{};
    tp.scrollV = -120;
    tp.eventTimeMs = 1234U;
    const auto p7 = SatelliteClient::encodeSessionPointerV7Payload(tp, 60, 98765432U);
    REQUIRE(p7.size() == static_cast<std::size_t>(proto::kPointerV7PayloadBytes));
    CHECK(p7.size() == 24U);

    // Keyboard (0x0019), PointerAbs (0x001B), PointerRel (0x001C), Pen (0x001E) sizes
    CHECK(SatelliteClient::encodeKeyboardPayload(0x04U, proto::kKeyFlagDown, proto::kHidModLCtrl,
                                                 1U, 100U)
              .size() == 10U);
    CHECK(SatelliteClient::encodePointerAbsPayload(32768U, 32768U, 1U, proto::kPointerAbsFlagMove,
                                                   0, 0, 1U, 100U)
              .size() == 16U);
    CHECK(SatelliteClient::encodePointerRelPayload(10, -5, 0U, proto::kPointerRelFlagRawGameDelta,
                                                   0, 0, 100U)
              .size() == 14U);
    CHECK(SatelliteClient::encodePenPayload(proto::kPenEventDown, proto::kPenToolPen, 1000U, 2000U,
                                            500U, 0, 0, 0U, 100U)
              .size() == 18U);

    // SessionMode (0x0020) encode + parse round-trip
    const auto modePayload = SatelliteClient::encodeSessionModePayload(
        proto::kSessionModeDesktop, proto::kSessionModeReasonUserOverride,
        proto::kSessionModeFlagCursorSeparate, 7U);
    REQUIRE(modePayload.size() == 8U);
    const auto mode =
        SatelliteClient::parseSessionModeMessage(modePayload.data(), modePayload.size());
    REQUIRE(mode.has_value());
    CHECK(mode->mode == proto::kSessionModeDesktop);
    CHECK(mode->reason == proto::kSessionModeReasonUserOverride);
    CHECK(mode->flags == proto::kSessionModeFlagCursorSeparate);
    CHECK(mode->screenEpoch == 7U);
}

TEST_CASE("DesktopInputMap translates Qt keys to USB HID and Win32 VK cleanly", "[input][d99]") {
    using namespace dish::input;
    const auto keyA = mapQtKeyToDesktopKey(0x41 /*Qt::Key_A*/, 0);
    CHECK(keyA.hidUsage == 0x04U);
    CHECK(keyA.winVk == 0x41U);

    const auto keyEnter = mapQtKeyToDesktopKey(0x01000004 /*Qt::Key_Return*/, 0);
    CHECK(keyEnter.hidUsage == 0x28U);
    CHECK(keyEnter.winVk == 0x0DU);

    const auto* chord = findSpecialKeyChord("ctrlAltDel");
    REQUIRE(chord != nullptr);
    CHECK(chord->hidUsage == 0x4CU);
    CHECK(chord->winVk == 0x2EU);
}

TEST_CASE("VirtualMouseController maps sticks to pointer/scroll and face buttons to mouse buttons",
          "[input][d99]") {
    using namespace dish::input;
    VirtualMouseController vm;

    // Deadzone suppresses tiny stick noise
    const auto idle = vm.step(1000, -1000, 500, -500, 0U, 0U, 0U, 0.016F);
    CHECK(idle.dx == 0);
    CHECK(idle.dy == 0);
    CHECK(idle.wheelV == 0);

    // Canonical D-99 sticks: Right stick = cursor, Left stick = scroll; A = left click.
    const auto moving = vm.step(0, 26000, 28000, -24000, 0U, 0U, 0x1000U, 0.016F);
    CHECK(moving.dx > 0);
    CHECK(moving.dy > 0);
    CHECK((moving.buttons & dish::proto::kPointerButtonLeft) != 0U);
    CHECK(moving.wheelV != 0);

    // X toggles drag-lock (holds left button without A/R2), Y fires OSK edge once.
    const auto dragOn = vm.step(0, 0, 0, 0, 0U, 0U, 0x4000U | 0x8000U, 0.016F);
    CHECK(dragOn.dragLockActive);
    CHECK((dragOn.buttons & dish::proto::kPointerButtonLeft) != 0U);
    CHECK(dragOn.oskRequested);
    const auto dragHold = vm.step(0, 0, 0, 0, 0U, 0U, 0x4000U | 0x8000U, 0.016F);
    CHECK(dragHold.dragLockActive);
    CHECK_FALSE(dragHold.oskRequested);

    // Opt-in swapSticks flips cursor back to Left stick and scroll to Right stick.
    vm.reset();
    vm.setSwapSticks(true);
    const auto swapped = vm.step(28000, -24000, 0, 26000, 0U, 0U, 0U, 0.016F);
    CHECK(swapped.dx > 0);
    CHECK(swapped.dy > 0);
    CHECK(swapped.wheelV != 0);
}

TEST_CASE("Clean-room Moonlight RTP video systematic Vandermonde RS FEC, short tail shard zeroing, "
          "direct destination-slot assembly, and audio reorder/RS(6,4)",
          "[moonlight][rtp][d98]") {
    using namespace dish::moonrtp;

    constexpr std::uint32_t kFrameIdx = 7U;
    constexpr std::uint16_t kDataShards = 4U;
    constexpr std::uint16_t kParityShards = 2U;
    constexpr std::uint16_t kTotalShards = kDataShards + kParityShards;
    constexpr std::size_t kPayloadLen = 64U;

    std::vector<std::uint8_t> flatData(static_cast<std::size_t>(kDataShards) * kPayloadLen, 0U);
    std::vector<std::uint8_t> expectedFrame;
    for (std::uint16_t i = 0U; i < kDataShards; ++i) {
        auto bytes = makeBytes(kPayloadLen, static_cast<std::uint8_t>(i + 1U));
        if (i == 0U) {
            // 8B frame header + H.264 IDR Annex-B start code
            bytes[8] = 0x00U;
            bytes[9] = 0x00U;
            bytes[10] = 0x00U;
            bytes[11] = 0x01U;
            bytes[12] = 0x65U;
        }
        std::memcpy(flatData.data() + (static_cast<std::size_t>(i) * kPayloadLen), bytes.data(),
                    kPayloadLen);
        expectedFrame.insert(expectedFrame.end(), bytes.begin(), bytes.end());
    }

    // Build exact systematic Vandermonde parity shards over GF(2^8) poly 0x11D.
    std::vector<std::vector<std::uint8_t>> parity(kParityShards,
                                                  std::vector<std::uint8_t>(kPayloadLen, 0U));
    for (std::uint16_t p = 0U; p < kParityShards; ++p) {
        REQUIRE(encodeVandermondeParityShard(kDataShards, kTotalShards, p, flatData.data(),
                                             kPayloadLen, kPayloadLen, parity[p].data()));
    }

    auto buildRtpPacket = [&](std::uint32_t frameIdx, std::uint16_t seq, std::uint16_t shardIdx,
                              const std::uint8_t* body, std::size_t bodyLen) {
        std::array<std::uint8_t, 32> hdr{};
        hdr[0] = 0x80U; // V=2
        hdr[1] = 0x60U; // PT=96
        hdr[2] = static_cast<std::uint8_t>((seq >> 8U) & 0xFFU);
        hdr[3] = static_cast<std::uint8_t>(seq & 0xFFU);
        hdr[16] = static_cast<std::uint8_t>(seq & 0xFFU);
        hdr[20] = static_cast<std::uint8_t>(frameIdx & 0xFFU);
        hdr[24] = kNvFlagContainsPicData | kNvFlagSof;
        const std::uint32_t fecInfo = (static_cast<std::uint32_t>(shardIdx) << 12U) |
                                      (static_cast<std::uint32_t>(kDataShards) << 22U) |
                                      (static_cast<std::uint32_t>(50U) << 4U);
        hdr[28] = static_cast<std::uint8_t>(fecInfo & 0xFFU);
        hdr[29] = static_cast<std::uint8_t>((fecInfo >> 8U) & 0xFFU);
        hdr[30] = static_cast<std::uint8_t>((fecInfo >> 16U) & 0xFFU);
        hdr[31] = static_cast<std::uint8_t>((fecInfo >> 24U) & 0xFFU);
        std::vector<std::uint8_t> pkt;
        pkt.reserve(hdr.size() + bodyLen);
        pkt.insert(pkt.end(), hdr.begin(), hdr.end());
        pkt.insert(pkt.end(), body, body + bodyLen);
        return pkt;
    };

    // Frame 6 pollutes all shard storage with non-zero bytes first, then Frame 7
    // arrives with a shorter out-of-order shard before larger shards and drops
    // data shards 1 and 3 to prove zero stale-tail corruption + direct-slot copy.
    VideoReassembler rx;
    std::vector<std::uint8_t> directSlot(4096U, 0U);
    bool gotFrame = false;
    bool gotKeyframe = false;
    bool usedFec = false;
    std::uint32_t gotFrameIdx = 0U;
    std::size_t gotSize = 0U;

    struct DirectCtx {
        std::vector<std::uint8_t>* slot;
        bool* gotFrame;
        bool* gotKeyframe;
        bool* usedFec;
        std::uint32_t* gotFrameIdx;
        std::size_t* gotSize;
    } dctx{&directSlot, &gotFrame, &gotKeyframe, &usedFec, &gotFrameIdx, &gotSize};

    VideoReassembler::Callbacks cbs{};
    cbs.ctx = &dctx;
    cbs.acquireDst = [](void* raw, std::size_t req, std::size_t& outCap) noexcept -> std::uint8_t* {
        auto* c = static_cast<DirectCtx*>(raw);
        outCap = c->slot->size();
        return req <= outCap ? c->slot->data() : nullptr;
    };
    cbs.onFrame = [](void* raw, const VideoReassembler::FrameReady& f) noexcept {
        auto* c = static_cast<DirectCtx*>(raw);
        *c->gotFrame = true;
        *c->gotKeyframe = f.keyframe;
        *c->usedFec = f.fec.recoveredWithFec;
        *c->gotFrameIdx = f.frameIndex;
        *c->gotSize = f.size;
        // Direct assembly must write directly into caller's destination slot.
        CHECK(f.data == c->slot->data());
    };

    // Pollute shard storage in frame 6 with 0xAA bytes.
    const std::vector<std::uint8_t> filler(128U, 0xAAU);
    for (std::uint16_t s = 0U; s < kDataShards; ++s) {
        const auto pkt = buildRtpPacket(kFrameIdx - 1U, static_cast<std::uint16_t>(50U + s), s,
                                        filler.data(), filler.size());
        rx.pushDatagram(pkt.data(), pkt.size(), cbs);
    }
    gotFrame = false;

    // Now drop data shards 1 and 3 on frame 7, deliver 2, 0, parity 0, parity 1!
    const std::array<std::uint16_t, 4> delivered = {2U, 0U, 4U, 5U};
    for (const std::uint16_t s : delivered) {
        const std::uint8_t* body =
            s < kDataShards ? (flatData.data() + (static_cast<std::size_t>(s) * kPayloadLen))
                            : parity[s - kDataShards].data();
        const auto pkt =
            buildRtpPacket(kFrameIdx, static_cast<std::uint16_t>(100U + s), s, body, kPayloadLen);
        rx.pushDatagram(pkt.data(), pkt.size(), cbs);
    }
    REQUIRE(gotFrame);
    CHECK(gotFrameIdx == kFrameIdx);
    CHECK(gotKeyframe);
    CHECK(usedFec);
    REQUIRE(gotSize == expectedFrame.size() - kFrameHeaderBytes);
    CHECK(std::memcmp(directSlot.data(), expectedFrame.data() + kFrameHeaderBytes, gotSize) == 0);

    // AudioReassembler: out-of-order shard 1 before shard 0 emits BOTH 0 and 1
    // contiguously once shard 0 arrives; missing shard 2 recovered via RS(6,4).
    AudioReassembler audioRx;
    constexpr std::size_t kAudioLen = 24U;
    std::vector<std::uint8_t> audioData(kAudioFecDataShards * kAudioLen, 0U);
    for (std::size_t i = 0U; i < kAudioFecDataShards; ++i) {
        const auto bytes = makeBytes(kAudioLen, static_cast<std::uint8_t>(40U + i));
        std::memcpy(audioData.data() + (i * kAudioLen), bytes.data(), kAudioLen);
    }
    std::array<std::uint8_t, kAudioLen> audioParity0{};
    REQUIRE(encodeVandermondeParityShard(static_cast<std::uint16_t>(kAudioFecDataShards),
                                         static_cast<std::uint16_t>(kAudioFecTotalShards), 0U,
                                         audioData.data(), kAudioLen, kAudioLen,
                                         audioParity0.data()));

    auto makeAudioDataPkt = [&](std::uint16_t seq, const std::uint8_t* body) {
        std::vector<std::uint8_t> pkt(kRtpHeaderBytes + kAudioLen, 0U);
        pkt[0] = 0x80U;
        pkt[1] = kAudioRtpPayloadOpus;
        pkt[2] = static_cast<std::uint8_t>((seq >> 8U) & 0xFFU);
        pkt[3] = static_cast<std::uint8_t>(seq & 0xFFU);
        std::memcpy(pkt.data() + kRtpHeaderBytes, body, kAudioLen);
        return pkt;
    };
    auto makeAudioFecPkt = [&](std::uint16_t baseSeq, std::uint8_t fecIdx,
                               const std::uint8_t* body) {
        std::vector<std::uint8_t> pkt(kRtpHeaderBytes + 12U + kAudioLen, 0U);
        pkt[0] = 0x80U;
        pkt[1] = kAudioRtpPayloadFec;
        pkt[kRtpHeaderBytes + 0] = fecIdx;
        pkt[kRtpHeaderBytes + 2] = static_cast<std::uint8_t>((baseSeq >> 8U) & 0xFFU);
        pkt[kRtpHeaderBytes + 3] = static_cast<std::uint8_t>(baseSeq & 0xFFU);
        std::memcpy(pkt.data() + kRtpHeaderBytes + 12U, body, kAudioLen);
        return pkt;
    };

    std::vector<std::uint16_t> emittedSeqs;
    std::vector<std::vector<std::uint8_t>> emittedPayloads;
    auto onOpus = [&](std::uint16_t seq, const std::uint8_t* opus, std::size_t len) {
        emittedSeqs.push_back(seq);
        emittedPayloads.emplace_back(opus, opus + len);
    };
    // Deliver seq 1 first -> nothing emitted yet.
    const auto p1 = makeAudioDataPkt(1U, audioData.data() + kAudioLen);
    audioRx.pushDatagram(p1.data(), p1.size(), onOpus);
    CHECK(emittedSeqs.empty());
    // Deliver seq 0 -> BOTH 0 and 1 emitted immediately in order!
    const auto p0 = makeAudioDataPkt(0U, audioData.data());
    audioRx.pushDatagram(p0.data(), p0.size(), onOpus);
    REQUIRE(emittedSeqs == std::vector<std::uint16_t>{0U, 1U});
    // Drop seq 2; deliver seq 3 + FEC parity 0 -> recovers seq 2 and emits 2 & 3!
    const auto p3 = makeAudioDataPkt(3U, audioData.data() + (3U * kAudioLen));
    audioRx.pushDatagram(p3.data(), p3.size(), onOpus);
    const auto pf = makeAudioFecPkt(0U, 0U, audioParity0.data());
    audioRx.pushDatagram(pf.data(), pf.size(), onOpus);
    REQUIRE(emittedSeqs == std::vector<std::uint16_t>{0U, 1U, 2U, 3U});
    CHECK(std::memcmp(emittedPayloads[2].data(), audioData.data() + (2U * kAudioLen), kAudioLen) ==
          0);
}

TEST_CASE("Moonlight extended ENet packets, XML vendor detection, and HostDedup precedence",
          "[moonlight][dedup][d98]") {
    using namespace dish::moonwire;
    using namespace dish::moonxml;
    using namespace dish::reducer;

    std::array<std::uint8_t, 128> buf{};
    CHECK(encodeKeyboard(buf.data(), true, 0x41, 0x01) >= 8U);
    CHECK(encodeMouseMoveAbs(buf.data(), 500, 300, 1920, 1080) >= 12U);
    CHECK(encodeMouseHScroll(buf.data(), 120) >= 6U);
    CHECK(encodeUtf8Text(buf.data(), "hi", 2U) >= 6U);

    // XML vendor & MAC extraction
    const std::string apolloXml =
        "<root status_code=\"200\"><hostname>LivingRoom</hostname>"
        "<uniqueid>uuid-apollo</uniqueid><appversion>7.1.431.-1</appversion>"
        "<mac>AA:BB:CC:DD:EE:FF</mac><ServerCodecModeSupport>257</ServerCodecModeSupport>"
        "<Permission>1</Permission><apollo_version>0.3.0</apollo_version></root>";
    const auto info = parseServerInfo(apolloXml);
    REQUIRE(info.has_value());
    CHECK(info->vendor == dish::moonproto::HostVendor::Apollo);
    CHECK(info->mac == "AA:BB:CC:DD:EE:FF");

    // HostDedup collapses same LAN IP / MAC into ONE PC card with Satellite > Apollo > Sunshine
    const std::vector<HostCandidate> candidates = {
        {"sun-1", "GamingPC", "192.168.1.42", "aa:bb:cc:dd:ee:ff", HostProtocol::Sunshine, false,
         false},
        {"sat-1", "GamingPC", "192.168.1.42", "AA:BB:CC:DD:EE:FF", HostProtocol::Satellite, false,
         false},
        {"apo-1", "GamingPC", "192.168.1.42", "AA:BB:CC:DD:EE:FF", HostProtocol::Apollo, false,
         false},
    };
    const auto merged = deduplicateLanHosts(candidates);
    REQUIRE(merged.size() == 1U);
    CHECK(merged[0].primary.protocol == HostProtocol::Satellite);
    CHECK(merged[0].alternates.size() == 2U);
}

TEST_CASE("SteamOS HandheldEnvironment, expanded HostBuiltInPad, and GamepadNavBridge chords",
          "[handheld][steamos][d100]") {
    using namespace dish::reducer;
    using namespace dish::source::nav;

    // Expanded built-in handheld controllers
    CHECK(isHostBuiltInPad(0x28DE, 0x1205)); // Steam Deck Neptune
    CHECK(isHostBuiltInPad(0x0B05, 0x1ABE)); // ROG Ally
    CHECK(isHostBuiltInPad(0x0B05, 0x1B4C)); // ROG Ally X
    CHECK(isHostBuiltInPad(0x17EF, 0x6182)); // Legion Go
    CHECK(isHostBuiltInPad(0x0DB0, 0x1901)); // MSI Claw
    CHECK(defaultPadIndex({false, true}, true) == 1);
    CHECK(defaultPadIndex({false, true}, false) == 0);

    // HandheldEnvironment Gamescope detection & override
    HandheldSignals gs{};
    gs.steamGamepadUi = true;
    gs.gamescopeWayland = true;
    const auto autoGs = evaluateHandheldMode(UiLayoutPreference::Auto, gs);
    CHECK(autoGs.handheldMode);
    CHECK(autoGs.insideGamescope);
    CHECK(autoGs.singleWindowPlay);

    const auto forcedDesktop = evaluateHandheldMode(UiLayoutPreference::Desktop, gs);
    CHECK_FALSE(forcedDesktop.handheldMode);
    CHECK(forcedDesktop.singleWindowPlay); // Gamescope ALWAYS stays single-window!

    // GamepadNavBridge dynamic family + Game Mode bypass + non-conflicting chords
    CHECK(detectGlyphFamily(0x28DE, 0x1205, "Steam Deck") == ControllerGlyphFamily::SteamDeck);
    CHECK(detectGlyphFamily(0x054C, 0x0CE6, "DualSense") == ControllerGlyphFamily::PlayStation);
    CHECK(detectGlyphFamily(0x057E, 0x2009, "Pro Controller") == ControllerGlyphFamily::Nintendo);
    CHECK(detectGlyphFamily(0x045E, 0x0B12, "Xbox") == ControllerGlyphFamily::Xbox);

    GamepadNavBridge nav;
    nav.setPlaySurfaceActive(true);
    nav.setPlayOverlayOpen(false);
    nav.setDesktopInputMode(false);

    // Unobstructed Game Mode: normal A press passes straight through (returns false)
    CHECK_FALSE(nav.processGamepadState(0x1000U, 0, 0, 0U, 100));
    // 4-button chord LB+RB+Select+Start (0x0100|0x0200|0x0020|0x0010 = 0x0330) is intercepted!
    CHECK(nav.processGamepadState(0x0330U, 0, 0, 0U, 200));
    // Release and test Hold Start 800 ms chord
    CHECK_FALSE(nav.processGamepadState(0x0000U, 0, 0, 0U, 250));
    CHECK_FALSE(nav.processGamepadState(0x0010U, 0, 0, 0U, 300));
    CHECK(nav.processGamepadState(0x0010U, 0, 0, 0U, 1150));
}

TEST_CASE("SteamShortcutVdf round-trip, WakeOnLan magic packet, and StreamQuickSettings defaults",
          "[steam][wol][quicksettings][d100][d101]") {
    using namespace dish::steam;
    using namespace dish::net;
    using namespace dish::screen;

    // Steam shortcuts.vdf binary round-trip + upsert idempotency
    ShortcutEntry existing;
    existing.appName = "Existing App";
    existing.exe = "\"/usr/bin/foo\"";
    existing.startDir = "\"/usr/bin\"";
    existing.appId = computeShortcutAppId(existing.exe, existing.appName);

    std::vector<ShortcutEntry> list = {existing};
    ShortcutEntry dishEntry;
    dishEntry.appName = "Dish";
    dishEntry.exe = "\"/usr/bin/dish\"";
    dishEntry.startDir = "\"/usr/bin\"";
    dishEntry.launchOptions = "--handheld";
    dishEntry.appId = computeShortcutAppId(dishEntry.exe, dishEntry.appName);

    const bool inserted = upsertDishShortcut(list, dishEntry);
    CHECK(inserted);
    REQUIRE(list.size() == 2U);
    const bool updated = upsertDishShortcut(list, dishEntry);
    CHECK_FALSE(updated); // Already present -> idempotent update
    REQUIRE(list.size() == 2U);

    const auto blob = serializeShortcutsVdf(list);
    const auto parsed = parseShortcutsVdf(blob.data(), blob.size());
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 2U);
    CHECK((*parsed)[0].appName == "Existing App");
    CHECK((*parsed)[1].appName == "Dish");
    CHECK((*parsed)[1].launchOptions == "--handheld");
    CHECK((dishEntry.appId & 0x80000000U) != 0U);

    // Wake-on-LAN MAC parse + 102-byte magic packet
    const auto mac = parseMacAddress("aa:bb:cc:dd:ee:ff");
    REQUIRE(mac.has_value());
    CHECK(dish::reducer::formatMacColonUpper("aa-bb-cc-dd-ee-ff") == "AA:BB:CC:DD:EE:FF");
    CHECK_FALSE(parseMacAddress("not-a-mac").has_value());

    const auto magic = buildWolMagicPacket(*mac);
    REQUIRE(magic.size() == kWolMagicPacketBytes);
    for (std::size_t i = 0; i < 6U; ++i) { CHECK(magic[i] == 0xFFU); }
    for (std::size_t rep = 0; rep < 16U; ++rep) {
        CHECK(std::memcmp(magic.data() + 6U + rep * 6U, mac->data(), 6U) == 0);
    }

    // StreamQuickSettings defaults & clamps
    StreamQuickSettings qs{};
    CHECK(qs.isDefaultAuto());
    qs.maxBitrateKbps = 999'999;
    qs.clamp();
    CHECK(qs.maxBitrateKbps == 250'000);
    CHECK_FALSE(qs.isDefaultAuto());
    CHECK(parseCodecPreference(codecPreferenceWireToken(CodecPreference::Av1)) ==
          CodecPreference::Av1);
    CHECK(parsePacingMode(pacingModeWireToken(FramePacingMode::Smooth)) == FramePacingMode::Smooth);
}

TEST_CASE("P0-1/P1-2 DMA-BUF surface identity, pool epochs, and GStreamer drm-format modifier",
          "[screen][dmabuf][d100][d101]") {
    using namespace dish::source::screen;

    const std::uint64_t e1 = nextDmaBufPoolEpoch();
    const std::uint64_t e2 = nextDmaBufPoolEpoch();
    CHECK(e1 > 0ULL);
    CHECK(e2 == e1 + 1ULL);

    CHECK(dmaBufFdSurfaceId(-1) == 0ULL);
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const std::string p = (tmp.path() + QStringLiteral("/buf.bin")).toStdString();
    const int fd = ::open(p.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    REQUIRE(fd >= 0);
    const std::uint64_t id1 = dmaBufFdSurfaceId(fd);
    const std::uint64_t id2 = dmaBufFdSurfaceId(fd);
    ::close(fd);
    CHECK(id1 != 0ULL);
    CHECK(id1 == id2);

    CHECK(parseGstDmaBufModifier("NV12:0x0100000000000001") == 0x0100000000000001ULL);
    CHECK(parseGstDmaBufModifier("P010:0x020000001022bb03") == 0x020000001022bb03ULL);
    CHECK(parseGstDmaBufModifier("NV12:0000000000000000") == 0ULL);
    CHECK(parseGstDmaBufModifier("NV12") == kDrmFormatModInvalid);
    CHECK(parseGstDmaBufModifier(nullptr) == kDrmFormatModInvalid);
    CHECK(parseGstDmaBufModifier("NV12:xyz") == kDrmFormatModInvalid);
}

TEST_CASE("P0-2 MultiStreamController stays crash-free during Moonlight Play & sleep-resume when "
          "activeStream_ is null",
          "[screen][moonlight][d98][d100]") {
    using namespace dish::source::screen;
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const auto settings =
        std::make_shared<QSettings>(tmp.path() + QStringLiteral("/p02.ini"), QSettings::IniFormat);

    // Persist one paired Moonlight host before constructing MoonlightManager.
    // RFC 5737 address so playMoonlightApp never dials an installed Moonlight host on localhost.
    dish::repository::MoonlightHost host;
    host.uuid = QStringLiteral("moon-p02-host");
    host.name = QStringLiteral("LivingRoomPC");
    host.address = QStringLiteral("192.0.2.10");
    host.httpPort = 47989;
    host.httpsPort = 47984;
    host.serverCertPem = QStringLiteral("stub-cert");
    dish::repository::MoonlightHostRepository repo(settings);
    repo.upsert(host);

    dish::net::ConnectionStore store(std::make_unique<QSettings>(
        tmp.path() + QStringLiteral("/p02_conn.ini"), QSettings::IniFormat));
    dish::net::WifiConnectionManager wifi(&store);
    dish::source::moon::MoonlightManager moonlight(settings);
    dish::composer::MultiStreamController mgr(&wifi, nullptr, {}, nullptr, &moonlight, nullptr);
    dish::qml::PlayViewModel ui(&mgr);

    mgr.playMoonlightApp(host.uuid, QStringLiteral("1"), QStringLiteral("Desktop"));
    CHECK_FALSE(mgr.isSatellitePlayOpen());
    CHECK(mgr.isMoonlightPlayOpen());
    CHECK(mgr.playSurfaceOpen());

    // Exercise every previously-crashing method with activeStream_ == nullptr!
    mgr.tickStatsForTest();
    mgr.tickHousekeepingForTest();
    const QVariantMap tel = ui.playTelemetryState();
    CHECK(tel.contains(QStringLiteral("telemetryLine1")));
    const QVariantMap win = ui.playWindowState();
    CHECK(win.value(QStringLiteral("isMoonlight")).toBool());
    const QVariantList cards = ui.playCards();
    CHECK(cards.size() >= 1);
    const QVariantMap sec = ui.screenSectionFor(QStringLiteral("mid:nonexistent"));
    CHECK(sec.value(QStringLiteral("visible")).toBool());

    // Simulate Steam Deck Moonlight sleep -> resume cycle (immediately re-opens Moonlight Play)
    mgr.power().prepareForSleep();
    CHECK_FALSE(mgr.isMoonlightPlayOpen());
    mgr.power().resumeFromSleep();
    CHECK(mgr.isMoonlightPlayOpen());
    CHECK(mgr.playSurfaceOpen());

    // Simulate Satellite sleep-resume wait state (sleepResumeActive_ == true, activeStream_ ==
    // null)
    mgr.leavePlaySurface();
    mgr.enterSleepResumeWaitForTest(QStringLiteral("mid:offline-pc"));
    CHECK(mgr.power().isReconnectingFromSleep());
    CHECK(mgr.playSurfaceOpen());
    mgr.tickStatsForTest();
    mgr.tickHousekeepingForTest();
    const QVariantMap sleepTel = ui.playTelemetryState();
    CHECK(sleepTel.contains(QStringLiteral("telemetryLine1")));
    const QVariantMap sleepWin = ui.playWindowState();
    CHECK(sleepWin.value(QStringLiteral("reconnecting")).toBool());
    CHECK_FALSE(ui.playCards().isEmpty());

    bool doneCalled = false;
    mgr.shutdown([&] { doneCalled = true; });
    CHECK(doneCalled);
    CHECK_FALSE(mgr.playSurfaceOpen());
}

TEST_CASE("P0-5 ScreenMediaSocket supports IPv4 & IPv6 sockets and peer parsing",
          "[screen][net][d98]") {
    using namespace dish::source::screen;
    const auto p4 = makeMediaPeer("127.0.0.1", 47998U);
    REQUIRE(p4.has_value());
    CHECK(p4->valid());
    CHECK(p4->addr.ss_family == AF_INET);

    const auto p6 = makeMediaPeer("::1", 47998U);
    REQUIRE(p6.has_value());
    CHECK(p6->valid());
    CHECK(p6->addr.ss_family == AF_INET6);

    const int s4 = openMediaSocket(AF_INET);
    REQUIRE(s4 >= 0);
    CHECK(mediaSocketPort(s4) > 0U);
    tuneMediaSocket(s4, AF_INET);
    ::close(s4);

    const int s6 = openMediaSocket(AF_INET6);
    if (s6 >= 0) {
        CHECK(mediaSocketPort(s6) > 0U);
        tuneMediaSocket(s6, AF_INET6);
        ::close(s6);
    }
}

TEST_CASE("P1-1 MediaStreamCipher decrypts multiple AES-128-CBC and AES-128-GCM packets with "
          "single key bind",
          "[moonlight][crypto][d98]") {
    using namespace dish::moonrtp;
    const std::array<std::uint8_t, 16> key{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    constexpr std::uint32_t kRikeyId = 0x12345678U;
    MediaStreamCipher cipher;
    cipher.setKey(key, kRikeyId);

    // AES-128-CBC multi-packet check
    EVP_CIPHER_CTX* encCbc = EVP_CIPHER_CTX_new();
    REQUIRE(encCbc != nullptr);
    for (std::uint16_t seq = 1U; seq <= 4U; ++seq) {
        const auto plain = makeBytes(30U, static_cast<std::uint8_t>(seq));
        std::array<std::uint8_t, 16> iv{};
        dish::bits::storeBe32(iv.data(), kRikeyId + static_cast<std::uint32_t>(seq));
        std::array<std::uint8_t, 64> ct{};
        int l1 = 0;
        int l2 = 0;
        REQUIRE(EVP_EncryptInit_ex(encCbc, EVP_aes_128_cbc(), nullptr, key.data(), iv.data()) == 1);
        REQUIRE(EVP_EncryptUpdate(encCbc, ct.data(), &l1, plain.data(),
                                  static_cast<int>(plain.size())) == 1);
        REQUIRE(EVP_EncryptFinal_ex(encCbc, ct.data() + l1, &l2) == 1);

        std::array<std::uint8_t, 64> out{};
        const auto decLen = cipher.decryptAudioCbc(
            seq, ct.data(), static_cast<std::size_t>(l1 + l2), out.data(), out.size());
        REQUIRE(decLen.has_value());
        REQUIRE(*decLen == plain.size());
        CHECK(std::memcmp(out.data(), plain.data(), plain.size()) == 0);
    }
    EVP_CIPHER_CTX_free(encCbc);

    // AES-128-GCM multi-packet check
    EVP_CIPHER_CTX* encGcm = EVP_CIPHER_CTX_new();
    REQUIRE(encGcm != nullptr);
    for (std::uint32_t seq = 10U; seq <= 14U; ++seq) {
        const auto plain = makeBytes(48U, static_cast<std::uint8_t>(seq));
        std::array<std::uint8_t, 12> iv{};
        dish::bits::storeLe32(iv.data() + 0, seq);
        dish::bits::storeLe32(iv.data() + 4, kRikeyId);
        iv[10] = 'V';
        std::array<std::uint8_t, 96> ct{};
        int l1 = 0;
        int l2 = 0;
        REQUIRE(EVP_EncryptInit_ex(encGcm, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1);
        REQUIRE(EVP_CIPHER_CTX_ctrl(encGcm, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1);
        REQUIRE(EVP_EncryptInit_ex(encGcm, nullptr, nullptr, key.data(), iv.data()) == 1);
        REQUIRE(EVP_EncryptUpdate(encGcm, ct.data(), &l1, plain.data(),
                                  static_cast<int>(plain.size())) == 1);
        REQUIRE(EVP_EncryptFinal_ex(encGcm, ct.data() + l1, &l2) == 1);
        REQUIRE(EVP_CIPHER_CTX_ctrl(encGcm, EVP_CTRL_GCM_GET_TAG, 16, ct.data() + l1 + l2) == 1);

        std::array<std::uint8_t, 96> out{};
        const auto decLen = cipher.decryptVideoGcm(
            seq, ct.data(), static_cast<std::size_t>(l1 + l2 + 16), out.data(), out.size());
        REQUIRE(decLen.has_value());
        REQUIRE(*decLen == plain.size());
        CHECK(std::memcmp(out.data(), plain.data(), plain.size()) == 0);
    }
    EVP_CIPHER_CTX_free(encGcm);
}

TEST_CASE("P1-3 PlaybackBuffer preserves 5.1 alignment on overflow and re-enters 1:1 fast path",
          "[screen][audio][d101]") {
    using namespace dish::screen;
    // 5.1 channel alignment on overflow: 6 channels does not divide 65536!
    PlaybackBuffer buf6(6U);
    std::vector<std::int16_t> frameChunk(kSoundPacketFrames * 6U);
    for (std::size_t f = 0U; f < kSoundPacketFrames; ++f) {
        for (std::size_t c = 0U; c < 6U; ++c) {
            frameChunk[(f * 6U) + c] = static_cast<std::int16_t>((c + 1U) * 1000U);
        }
    }
    std::size_t accepted = 0U;
    for (int i = 0; i < 100; ++i) {
        if (buf6.add(frameChunk.data(), kSoundPacketFrames)) { ++accepted; }
    }
    CHECK(accepted > 0U);
    CHECK(accepted < 100U);
    // Drain and verify channel 0..5 NEVER rotated!
    std::vector<std::int16_t> out(kSoundPacketFrames * 6U, 0);
    buf6.want(kSoundPacketFrames);
    buf6.play(out.data(), kSoundPacketFrames);
    for (std::size_t f = 0U; f < kSoundPacketFrames; ++f) {
        CHECK(out[(f * 6U) + 0U] == 1000);
        CHECK(out[(f * 6U) + 5U] == 6000);
    }

    // Deadband re-entry back to exact 1:1 fast path after drift excursion.
    PlaybackBuffer buf2(2U);
    std::vector<std::int16_t> stereoChunk(kSoundPacketFrames * 2U, 1200);
    for (int i = 0; i < 6; ++i) { buf2.add(stereoChunk.data(), kSoundPacketFrames); }
    std::vector<std::int16_t> out2(kSoundPacketFrames * 2U, 0);
    buf2.play(out2.data(), kSoundPacketFrames); // triggers drift > 1.0
    CHECK(buf2.currentDriftRatio() > 1.0);
    // Drain down into target depth cushion (480 frames), then feed 1:1 steady
    // packets (240 in / 240 out) until deadband decays and re-aligns.
    while (buf2.waitingFrames() > 500U) { buf2.play(out2.data(), kSoundPacketFrames); }
    for (int step = 0; step < 160 && !buf2.isFastPathAligned(); ++step) {
        if (buf2.waitingFrames() <= 240U) { buf2.add(stereoChunk.data(), kSoundPacketFrames); }
        buf2.play(out2.data(), kSoundPacketFrames);
    }
    CHECK(buf2.isFastPathAligned());
    CHECK(buf2.currentDriftRatio() == Catch::Approx(1.0));
}

TEST_CASE("P1-5/P2-2 CursorMailbox & GamepadNavBridge lock-free queue and Desktop VirtualMouse",
          "[screen][input][d99][d100]") {
    using namespace dish::screen;
    CursorMailbox mailbox;
    CursorShapeSnapshot snap{};
    mailbox.publishStandard(true, 100, 200, 3U, kCursorStandardIBeam);
    REQUIRE(mailbox.read(snap));
    CHECK(snap.active);
    CHECK(snap.visible);
    CHECK(snap.standardShapeId == kCursorStandardIBeam);
    CHECK_FALSE(snap.isCustomRgba);

    const std::array<std::uint8_t, 16> rgba2x2{255, 0, 0,   255, 0,   255, 0,   255,
                                               0,   0, 255, 255, 255, 255, 255, 255};
    mailbox.publishCustomRgba(true, 12, 34, 4U, 2U, 2U, 1U, 1U, rgba2x2.data(), rgba2x2.size());
    REQUIRE(mailbox.read(snap));
    CHECK(snap.isCustomRgba);
    CHECK(snap.width == 2U);
    CHECK(snap.height == 2U);
    CHECK(snap.rgbaBytes == 16U);

    // GamepadNavBridge lock-free discrete queue + Desktop Mode VirtualMouse
    dish::source::nav::GamepadNavBridge nav;
    int overlayCount = 0;
    int vmEvents = 0;
    int totalDx = 0;
    QObject::connect(&nav, &dish::source::nav::GamepadNavBridge::playOverlayChordTriggered,
                     [&] { ++overlayCount; });
    QObject::connect(&nav, &dish::source::nav::GamepadNavBridge::virtualMouseMoved,
                     [&](int dx, int, std::uint8_t, int, int) {
                         ++vmEvents;
                         totalDx += dx;
                     });
    nav.setPlaySurfaceActive(true);
    nav.setPlayOverlayOpen(false);
    nav.setDesktopInputMode(true);

    // Canonical D-99 sticks: Right stick moves cursor (dx > 0), Left stick scrolls.
    CHECK(nav.processGamepadState(0U, 0, 0, 0U, 100, 30000, 0, 0U, 0U));
    CHECK(nav.processGamepadState(0U, 0, 0, 0U, 116, 30000, 0, 0U, 0U));
    // 4-button overlay chord still fires cleanly in Desktop Mode.
    CHECK(nav.processGamepadState(0x0330U, 0, 0, 0U, 132, 0, 0, 0U, 0U));
    nav.drainPendingEvents();
    CHECK(overlayCount == 1);
    CHECK(vmEvents == 1);
    CHECK(totalDx > 0);
}
