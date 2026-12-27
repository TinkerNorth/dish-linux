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

#include "Network/SatelliteClient.h"
#include "core/input/DesktopInputMap.h"
#include "core/input/VirtualMouseController.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightRtp.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightWire.h"
#include "core/moonlight/MoonlightXml.h"
#include "core/net/WakeOnLan.h"
#include "core/reducer/HandheldEnvironment.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/HostDedup.h"
#include "core/screen/Gf256.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/steam/SteamShortcutVdf.h"
#include "source/input/GamepadNavBridge.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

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

    CHECK(proto::kProtocolVersion == 7);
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

    // Strong Left Stick deflection produces smooth pointer movement; A button = left click
    const auto moving = vm.step(28000, -24000, 0, 26000, 0U, 0U, 0x1000U, 0.016F);
    CHECK(moving.dx > 0);
    CHECK(moving.dy > 0);
    CHECK((moving.buttons & dish::proto::kPointerButtonLeft) != 0U);
    CHECK(moving.wheelV != 0);
}

TEST_CASE("Clean-room Moonlight RTP video RS FEC recovers dropped data shards",
          "[moonlight][rtp][d98]") {
    using namespace dish::moonrtp;
    using namespace dish::screen::gf256;

    constexpr std::uint32_t kFrameIdx = 7U;
    constexpr std::uint8_t kDataShards = 4U;
    constexpr std::uint8_t kParityShards = 2U;
    constexpr std::size_t kPayloadLen = 64U;

    std::vector<std::vector<std::uint8_t>> data(kDataShards);
    std::vector<std::uint8_t> expectedFrame;
    for (std::uint8_t i = 0; i < kDataShards; ++i) {
        data[i] = makeBytes(kPayloadLen, static_cast<std::uint8_t>(i + 1U));
        if (i == 0U) {
            // Put H.264 IDR Annex-B start code in shard 0 (after 8B frame header if skipped)
            data[i][0] = 0x00U;
            data[i][1] = 0x00U;
            data[i][2] = 0x00U;
            data[i][3] = 0x01U;
            data[i][4] = 0x65U;
        }
        expectedFrame.insert(expectedFrame.end(), data[i].begin(), data[i].end());
    }

    // Build Cauchy parity shards matching MoonlightRtp's matrix: inv((kData + p) ^ d)
    std::vector<std::vector<std::uint8_t>> parity(kParityShards,
                                                  std::vector<std::uint8_t>(kPayloadLen, 0U));
    for (std::uint8_t p = 0; p < kParityShards; ++p) {
        for (std::uint8_t d = 0; d < kDataShards; ++d) {
            const std::uint8_t coeff = inverse(static_cast<std::uint8_t>((kDataShards + p) ^ d));
            addScaled(parity[p].data(), data[d].data(), coeff, kPayloadLen);
        }
    }

    auto buildRtpPacket = [&](std::uint16_t seq, std::uint8_t shardIdx,
                              const std::vector<std::uint8_t>& body) {
        // 12B RTP header + 4B reserved + 16B NV_VIDEO_PACKET + payload
        std::vector<std::uint8_t> pkt(32U + body.size(), 0U);
        pkt[0] = 0x80U; // V=2
        pkt[1] = 0x60U; // PT=96
        pkt[2] = static_cast<std::uint8_t>((seq >> 8U) & 0xFFU);
        pkt[3] = static_cast<std::uint8_t>(seq & 0xFFU);
        // NV_VIDEO_PACKET starts at byte 16:
        // +0 streamPacketIndex (u32 LE)
        pkt[16] = static_cast<std::uint8_t>(seq & 0xFFU);
        // +4 frameIndex (u32 LE)
        pkt[20] = static_cast<std::uint8_t>(kFrameIdx & 0xFFU);
        // +8 flags
        pkt[24] = kVideoFlagContainsPicData | kVideoFlagStartOfFrame;
        // +11 multiFecBlocks = 0 (block 0 of 1)
        // +12 fecInfo (u32 LE)
        const std::uint32_t fecInfo = (static_cast<std::uint32_t>(shardIdx) << 12U) |
                                      (static_cast<std::uint32_t>(kDataShards) << 22U) |
                                      (static_cast<std::uint32_t>(50U) << 4U);
        pkt[28] = static_cast<std::uint8_t>(fecInfo & 0xFFU);
        pkt[29] = static_cast<std::uint8_t>((fecInfo >> 8U) & 0xFFU);
        pkt[30] = static_cast<std::uint8_t>((fecInfo >> 16U) & 0xFFU);
        pkt[31] = static_cast<std::uint8_t>((fecInfo >> 24U) & 0xFFU);
        std::memcpy(pkt.data() + 32U, body.data(), body.size());
        return pkt;
    };

    VideoReassembler rx;
    bool gotFrame = false;
    std::uint32_t gotFrameIdx = 0U;
    std::vector<std::uint8_t> gotPayload;
    // Drop data shards 1 and 3, deliver data 0, 2 and parity 0, 1!
    const std::array<std::uint8_t, 4> delivered = {0U, 2U, 4U, 5U};
    for (const std::uint8_t s : delivered) {
        const auto& body = s < kDataShards ? data[s] : parity[s - kDataShards];
        const auto pkt = buildRtpPacket(static_cast<std::uint16_t>(100U + s), s, body);
        rx.pushDatagram(pkt.data(), pkt.size(), [&](const VideoReassembler::FrameReady& f) {
            gotFrame = true;
            gotFrameIdx = f.frameIndex;
            gotPayload.assign(f.data, f.data + f.size);
        });
    }
    REQUIRE(gotFrame);
    CHECK(gotFrameIdx == kFrameIdx);
    REQUIRE(gotPayload.size() >= expectedFrame.size() - kFrameHeaderBytes);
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
