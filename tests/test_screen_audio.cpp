// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/LaneReceiver.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "source/screen/ScreenAudioOutput.h"

#include <catch2/catch_test_macros.hpp>
#include <opus.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

using namespace dish::screen;

TEST_CASE("ScreenWire: AudioHeader bits 2..3 channel encoding & EndReason::AdminStopped = 14",
          "[screen][audio][wire]") {
    CHECK(audioFlagsForChannels(2U) == kAudioFlagCh20);
    CHECK(audioFlagsForChannels(6U) == kAudioFlagCh51);
    CHECK(audioFlagsForChannels(8U) == kAudioFlagCh71);
    CHECK(audioChannelsFromFlags(kAudioFlagCh20, 2U) == 2U);
    CHECK(audioChannelsFromFlags(kAudioFlagCh51, 2U) == 6U);
    CHECK(audioChannelsFromFlags(kAudioFlagCh71, 2U) == 8U);
    CHECK(audioChannelsFromFlags(kAudioFlagChLegacy, 6U) == 6U);

    // Round-trip AudioMessage wire encode/decode preserves channel bits & pcm16 flag.
    AudioHeader hdr{};
    hdr.seq = 42U;
    hdr.sendTimeUs = 123456U;
    hdr.pcm16 = true;
    hdr.flags = static_cast<std::uint8_t>(kAudioFlagPcm16 | audioFlagsForChannels(8U));
    std::array<std::uint8_t, 16> payload{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    std::array<std::uint8_t, 64> raw{};
    const std::size_t encodedLen = encodeAudio(hdr, payload, {}, raw);
    REQUIRE(encodedLen == kAudioHeaderBytes + payload.size());
    const auto parsed = decodeAudio(std::span<const std::uint8_t>(raw.data(), encodedLen));
    REQUIRE(parsed.has_value());
    CHECK(parsed->header.channels(2U) == 8U);
    CHECK(parsed->header.pcm16);
    CHECK(parsed->primary.size() == payload.size());

    // ERR-WIRE-13: EndReason::AdminStopped = 14.
    CHECK(static_cast<std::uint8_t>(EndReason::AdminStopped) == 14U);
    CHECK(endReasonFromWire(14U) == EndReason::AdminStopped);
    CHECK(std::string_view(endReasonName(EndReason::AdminStopped)) == "adminStopped");
    CHECK(playEndKindOf("adminStopped") == PlayEndKind::AdminStopped);
}

TEST_CASE("SoundDecoder: live 2.0 <-> 5.1 <-> 7.1 bank switch, 960-frame scratch & PCM16 Vorbis "
          "surround remap",
          "[screen][audio][d110]") {
    // Direct Vorbis -> OS surround channel remap checks (5.1 and 7.1).
    std::array<std::int16_t, 6> vorbis51{10, 20, 30, 40, 50, 60};
    remapVorbisSurroundToOsOrder(vorbis51.data(), 1U, 6U);
    CHECK(vorbis51[0] == 10); // FL
    CHECK(vorbis51[1] == 30); // FR
    CHECK(vorbis51[2] == 20); // FC
    CHECK(vorbis51[3] == 60); // LFE
    CHECK(vorbis51[4] == 40); // RL
    CHECK(vorbis51[5] == 50); // RR

    std::array<std::int16_t, 8> vorbis71{1, 2, 3, 4, 5, 6, 7, 8};
    remapVorbisSurroundToOsOrder(vorbis71.data(), 1U, 8U);
    CHECK(vorbis71[0] == 1); // FL
    CHECK(vorbis71[1] == 3); // FR
    CHECK(vorbis71[2] == 2); // FC
    CHECK(vorbis71[3] == 8); // LFE
    CHECK(vorbis71[4] == 6); // RL
    CHECK(vorbis71[5] == 7); // RR
    CHECK(vorbis71[6] == 4); // SL
    CHECK(vorbis71[7] == 5); // SR

    // SoundDecoder + PlaybackBuffer live 2.0 -> 6.0 -> 8.0 PCM16 round-trip.
    PlaybackBuffer pb(2U);
    SoundDecoder dec(pb, 2U);
    REQUIRE(dec.isReady());
    CHECK(dec.channels() == 2U);

    // Switch to 5.1 via packet.channels and decode 48 frames of Vorbis-order PCM16.
    constexpr std::size_t kFrames51 = 48U;
    std::array<std::int16_t, kFrames51 * 6U> in51{};
    for (std::size_t f = 0U; f < kFrames51; ++f) {
        in51[(f * 6U) + 0U] = 10;
        in51[(f * 6U) + 1U] = 20;
        in51[(f * 6U) + 2U] = 30;
        in51[(f * 6U) + 3U] = 40;
        in51[(f * 6U) + 4U] = 50;
        in51[(f * 6U) + 5U] = 60;
    }
    SoundPacket pkt51{};
    pkt51.seq = 1U;
    pkt51.sendTimeUs = 5000U;
    pkt51.pcm16 = true;
    pkt51.channels = 6U;
    pkt51.primaryBytes = static_cast<std::uint16_t>(in51.size() * sizeof(std::int16_t));
    std::memcpy(pkt51.bytes.data(), in51.data(), pkt51.primaryBytes);
    dec.take(pkt51);
    CHECK(dec.channels() == 6U);
    CHECK(pb.channels() == 6U);
    CHECK(pb.waitingFrames() == kFrames51);

    // Feed enough 5.1 packets to clear PlaybackBuffer prefill and verify remapped samples.
    for (std::uint32_t s = 2U; s <= 12U; ++s) {
        pkt51.seq = s;
        pkt51.sendTimeUs = s * 5000U;
        dec.take(pkt51);
    }
    std::array<std::int16_t, kFrames51 * 6U> out51{};
    pb.play(out51.data(), kFrames51);
    CHECK(out51[0] == 10); // FL
    CHECK(out51[1] == 30); // FR
    CHECK(out51[2] == 20); // FC
    CHECK(out51[3] == 60); // LFE
    CHECK(out51[4] == 40); // RL
    CHECK(out51[5] == 50); // RR

    // Live switch to 7.1 clears buffer cleanly and remaps 7.1 Vorbis -> OS order.
    constexpr std::size_t kFrames71 = 48U;
    std::array<std::int16_t, kFrames71 * 8U> in71{};
    for (std::size_t f = 0U; f < kFrames71; ++f) {
        in71[(f * 8U) + 0U] = 1;
        in71[(f * 8U) + 1U] = 2;
        in71[(f * 8U) + 2U] = 3;
        in71[(f * 8U) + 3U] = 4;
        in71[(f * 8U) + 4U] = 5;
        in71[(f * 8U) + 5U] = 6;
        in71[(f * 8U) + 6U] = 7;
        in71[(f * 8U) + 7U] = 8;
    }
    SoundPacket pkt71{};
    pkt71.seq = 13U;
    pkt71.sendTimeUs = 65000U;
    pkt71.pcm16 = true;
    pkt71.channels = 8U;
    pkt71.primaryBytes = static_cast<std::uint16_t>(in71.size() * sizeof(std::int16_t));
    std::memcpy(pkt71.bytes.data(), in71.data(), pkt71.primaryBytes);
    for (std::uint32_t s = 13U; s <= 24U; ++s) {
        pkt71.seq = s;
        pkt71.sendTimeUs = s * 5000U;
        dec.take(pkt71);
    }
    CHECK(dec.channels() == 8U);
    CHECK(pb.channels() == 8U);
    std::array<std::int16_t, kFrames71 * 8U> out71{};
    pb.play(out71.data(), kFrames71);
    CHECK(out71[0] == 1); // FL
    CHECK(out71[1] == 3); // FR
    CHECK(out71[2] == 2); // FC
    CHECK(out71[3] == 8); // LFE
    CHECK(out71[4] == 6); // RL
    CHECK(out71[5] == 7); // RR
    CHECK(out71[6] == 4); // SL
    CHECK(out71[7] == 5); // SR

    // ScreenAudioOutput headphone-only node.dont-reconnect policy (DESK-EDGE-11).
    using Policy = dish::source::screen::ScreenAudioOutput::EndpointLossPolicy;
    CHECK(dish::source::screen::ScreenAudioOutput::shouldSetDontReconnect(Policy::RecoverOrStop,
                                                                          true));
    CHECK_FALSE(dish::source::screen::ScreenAudioOutput::shouldSetDontReconnect(
        Policy::RecoverOrStop, false));
    CHECK_FALSE(dish::source::screen::ScreenAudioOutput::shouldSetDontReconnect(
        Policy::AlwaysRecover, true));
}

TEST_CASE("SoundDecoder: decodes real libopus 10 ms (480-frame) and 20 ms (960-frame) packets "
          "(ERR-WIRE-20)",
          "[screen][audio][d110][opus]") {
    int err = OPUS_OK;
    OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(kSoundRateHz), 2,
                                           OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc != nullptr);
    REQUIRE(err == OPUS_OK);

    for (const std::size_t frameCount : {std::size_t{480U}, std::size_t{960U}}) {
        PlaybackBuffer pb(2U);
        SoundDecoder dec(pb, 2U);
        REQUIRE(dec.isReady());

        std::array<std::int16_t, 960U * 2U> pcmIn{};
        for (std::size_t f = 0U; f < frameCount; ++f) {
            const double t = static_cast<double>(f) / static_cast<double>(kSoundRateHz);
            const auto sample =
                static_cast<std::int16_t>(10000.0 * std::sin(2.0 * 3.141592653589793 * 440.0 * t));
            pcmIn[f * 2U] = sample;
            pcmIn[(f * 2U) + 1U] = sample;
        }
        std::array<std::uint8_t, 512U> encoded{};
        const int encLen = opus_encode(enc, pcmIn.data(), static_cast<int>(frameCount),
                                       encoded.data(), static_cast<opus_int32>(encoded.size()));
        REQUIRE(encLen > 0);

        SoundPacket pkt{};
        pkt.seq = 1U;
        pkt.sendTimeUs = 20000U;
        pkt.channels = 2U;
        pkt.primaryBytes = static_cast<std::uint16_t>(encLen);
        std::memcpy(pkt.bytes.data(), encoded.data(), static_cast<std::size_t>(encLen));
        dec.take(pkt);
        CHECK(pb.waitingFrames() == frameCount);
    }

    opus_encoder_destroy(enc);
}
