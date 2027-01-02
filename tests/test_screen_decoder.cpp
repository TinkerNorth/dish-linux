// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tests for Checkpoint 2 media, decoder, audio output, MPRIS2, and wake hold:
//   - Runtime video capability probe (strictly LGPL, handles partial/ffmpeg-free)
//   - Real end-to-end LGPL software H.264 Baseline Annex-B I_PCM decode via
//     DecoderLink -> ScreenVideoDecoder -> VideoFrameExchange + eventfd wake
//   - Raw POSIX UDP ScreenMediaSocket + ScreenMediaReceiver loopback transfer
//   - ScreenAudioOutput headless 5 ms Opus -> PlaybackBuffer -> pullSamples
//   - ScreenMpris metadata ("PC sound" / "Dish", zero PC name) and controls
//   - KeepAwake 10-minute still-picture display hold lapse (never for sound alone)

#include "composer/WakeStateComposer.h"
#include "core/reducer/KeepAwake.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardPlan.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/GStreamerHwDecoder.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaReceiver.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenMpris.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <catch2/catch_test_macros.hpp>

#include <opus/opus.h>
#include <poll.h>
#include <sodium.h>
#include <unistd.h>

#include <QStringList>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <thread>
#include <vector>

using namespace dish::source::screen;
using namespace dish::screen;

namespace {

#if defined(DISH_HAS_FFMPEG) || defined(DISH_HAS_OPENH264)
// Minimal valid 16x16 H.264 Baseline Annex-B SPS + PPS + I_PCM IDR slice
// encoding uniform luma Y=0x80, Cb=0x60, Cr=0xA0 (zero 0x00 bytes in payload so
// no emulation prevention is required).
std::vector<std::uint8_t> make16x16H264IPcmFrame(std::uint8_t yVal, std::uint8_t uVal,
                                                 std::uint8_t vVal) {
    std::vector<std::uint8_t> out = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x0A, 0xDD, 0xC4, 0x00, 0x00, 0x00, 0x01,
        0x68, 0xCE, 0x38, 0x80, 0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x86, 0x80,
    };
    out.insert(out.end(), 256U, yVal);
    out.insert(out.end(), 64U, uVal);
    out.insert(out.end(), 64U, vVal);
    out.push_back(0x80U);
    return out;
}
#endif

} // namespace

TEST_CASE("ScreenVideoDecoder: videoCapabilitiesFromOpened maps probed decoders deterministically",
          "[screen][decoder]") {
    SECTION("empty probe yields no offered codecs") {
        const VideoCapabilities caps = videoCapabilitiesFromOpened(OpenedVideoDecoders{});
        CHECK(caps.codecs.empty());
        CHECK(caps.advertisedCodecs.empty());
        CHECK_FALSE(caps.supports(VideoCodecId::H264));
    }

    SECTION("software-only AV1 is withheld while software H.264 and HEVC stay offered without "
            "HDR10") {
        OpenedVideoDecoders opened;
        opened.av1 = {{DecoderBackend::Software}, true};
        opened.hevc = {{DecoderBackend::Software}, true};
        opened.h264 = {{DecoderBackend::Software}, true};

        const VideoCapabilities caps = videoCapabilitiesFromOpened(opened);
        CHECK(caps.advertisedCodecs == std::vector<std::string>{"hevc", "h264"});
        CHECK_FALSE(caps.supports(VideoCodecId::Av1));
        CHECK(caps.supports(VideoCodecId::Hevc));
        CHECK(caps.supports(VideoCodecId::H264));
        CHECK_FALSE(caps.hdr10Supported(VideoCodecId::Hevc));
        CHECK_FALSE(caps.hdr10Supported(VideoCodecId::H264));
        for (const auto& entry : caps.codecs) { CHECK_FALSE(entry.chroma444); }
    }

    SECTION("hardware codecs preserve priority order and advertise HDR10 only for HW HEVC/AV1 "
            "Main10") {
        OpenedVideoDecoders opened;
        opened.av1 = {{DecoderBackend::Vaapi, DecoderBackend::Software}, false};
        opened.hevc = {{DecoderBackend::Vaapi, DecoderBackend::Vulkan}, true};
        opened.h264 = {{DecoderBackend::Vaapi, DecoderBackend::Software}, true};

        const VideoCapabilities caps = videoCapabilitiesFromOpened(opened);
        CHECK(caps.advertisedCodecs == std::vector<std::string>{"av1", "hevc", "h264"});
        REQUIRE(caps.codecs.size() == 3U);
        CHECK(caps.codecs[0].backends ==
              std::vector<DecoderBackend>{DecoderBackend::Vaapi, DecoderBackend::Software});
        CHECK_FALSE(caps.hdr10Supported(VideoCodecId::Av1));
        CHECK(caps.hdr10Supported(VideoCodecId::Hevc));
        CHECK_FALSE(caps.hdr10Supported(VideoCodecId::H264));
        for (const auto& entry : caps.codecs) { CHECK_FALSE(entry.chroma444); }

        opened.av1.hwMain10 = true;
        CHECK(videoCapabilitiesFromOpened(opened).hdr10Supported(VideoCodecId::Av1));
    }
}

TEST_CASE("ScreenVideoDecoder: runtime capability probe succeeds cleanly", "[screen][decoder]") {
    const OpenedVideoDecoders opened = probeVideoDecoders();
    const VideoCapabilities caps = videoCapabilitiesFromOpened(opened);
    CHECK(caps.advertisedCodecs.size() == caps.codecs.size());
    for (const auto& entry : caps.codecs) {
        CHECK_FALSE(entry.backends.empty());
        CHECK_FALSE(entry.wireName.empty());
        CHECK_FALSE(entry.chroma444);
    }
#if defined(DISH_HAS_FFMPEG) || defined(DISH_HAS_OPENH264)
    CHECK(caps.supports(VideoCodecId::H264));
#endif
    CHECK(probeVideoCapabilities().advertisedCodecs == caps.advertisedCodecs);
    CHECK(std::string_view(gstHwFactoryName(false, GstHwBackendKind::Va)) == "vah264dec");
    CHECK(std::string_view(gstHwFactoryName(true, GstHwBackendKind::Va)) == "vahevcdec");
    CHECK(std::string_view(gstHwFactoryName(false, GstHwBackendKind::Vaapi)) == "vaapih264dec");
    CHECK(std::string_view(gstHwFactoryName(true, GstHwBackendKind::Vaapi)) == "vaapihevcdec");
    CHECK(std::string_view(gstHwFactoryName(false, GstHwBackendKind::Nvdec)) == "nvh264dec");
    CHECK(std::string_view(gstHwFactoryName(true, GstHwBackendKind::Nvdec)) == "nvhevcdec");
    CHECK(std::string_view(gstHwFactoryName(false, GstHwBackendKind::V4l2)) == "v4l2h264dec");
    CHECK(std::string_view(gstHwFactoryName(true, GstHwBackendKind::V4l2)) == "v4l2hevcdec");
}

TEST_CASE("ScreenVideoDecoder: decodes real H.264 Annex-B I_PCM frame end-to-end into "
          "VideoFrameExchange",
          "[screen][decoder]") {
#if !defined(DISH_HAS_FFMPEG) && !defined(DISH_HAS_OPENH264)
    if (std::getenv("CI") != nullptr) { FAIL("CI build must enable FFmpeg or OpenH264"); }
    SKIP("Neither FFmpeg nor OpenH264 enabled in this build");
#else
    const VideoCapabilities caps = probeVideoCapabilities();
    const ProbedVideoCodec* h264 = caps.find(VideoCodecId::H264);
    if (h264 == nullptr || std::find(h264->backends.begin(), h264->backends.end(),
                                     DecoderBackend::Software) == h264->backends.end()) {
        if (std::getenv("CI") != nullptr) {
            FAIL("H.264 software decoder must be present in CI");
        }
        SKIP("H.264 software decoder not present on this host (e.g. ffmpeg-free)");
    }

    StreamClock clock;
    DecoderLink link;
    VideoFrameExchange exchange;
    const int notifyFd = openWakeFd();
    REQUIRE(notifyFd >= 0);
    exchange.setNotifyEventFd(notifyFd);

    ScreenVideoDecoder::Callbacks cbs;
    ScreenVideoDecoder decoder(VideoCodecId::H264, {DecoderBackend::Software}, 60U, link, clock,
                               exchange, cbs);
    REQUIRE(decoder.start());
    CHECK(decoder.activeBackend() == DecoderBackend::Software);

    const auto bitstream = make16x16H264IPcmFrame(0x80U, 0x60U, 0xA0U);
    for (std::uint32_t fid = 1U; fid <= 3U; ++fid) {
        const ReadyFrame rf{bitstream.data(),
                            static_cast<std::uint32_t>(bitstream.size()),
                            fid,
                            link.life.load(std::memory_order_acquire),
                            static_cast<std::uint8_t>(fid & 0x0FU),
                            /*keyframe=*/true};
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
            drainWakeFd(notifyFd);
            if (exchange.frameCount() >= 1ULL) {
                gotFrame = true;
                break;
            }
        }
    }
    REQUIRE(gotFrame);

    const VideoFrame* frame = exchange.acquireLatest();
    REQUIRE(frame != nullptr);
    CHECK(frame->width == 16U);
    CHECK(frame->height == 16U);
    CHECK(frame->format == VideoPixelFormat::Nv12);
    REQUIRE(frame->yPlane.size() >= 256U);
    REQUIRE(frame->uvPlane.size() >= 128U);
    CHECK(frame->yPlane[0] == 0x80U);
    CHECK(frame->uvPlane[0] == 0x60U);
    CHECK(frame->uvPlane[1] == 0xA0U);

    DecodedFrame df;
    bool gotDecoded = false;
    const auto decodedDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < decodedDeadline) {
        if (link.decoded.pop(&df, 1U) == 1U) {
            gotDecoded = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(gotDecoded);
    CHECK(df.shown);
    CHECK(df.frame >= 1U);
    CHECK_FALSE(decoder.failed());

    decoder.stop();
    exchange.setNotifyEventFd(-1);
    ::close(notifyFd);
#endif
}

TEST_CASE("ScreenVideoDecoder: validates strictly 2-plane semi-planar DMA-BUF formats and rejects "
          "3-plane YUV420P",
          "[screen][decoder]") {
    constexpr std::uint32_t kDrmFormatYuv420 = 0x32315559U; // 'YU12'
    bool isP010 = false;

    // Valid single-layer NV12 and P010.
    CHECK(validateDmaBufLayerFormats({kDrmFormatNv12, 0U, 0U, 0U}, {2U, 0U, 0U, 0U}, 1U, isP010));
    CHECK_FALSE(isP010);
    CHECK(validateDmaBufLayerFormats({kDrmFormatP010, 0U, 0U, 0U}, {2U, 0U, 0U, 0U}, 1U, isP010));
    CHECK(isP010);

    // Valid two-layer R8+GR88 and R16+GR32.
    CHECK(validateDmaBufLayerFormats({kDrmFormatR8, kDrmFormatGr88, 0U, 0U}, {1U, 1U, 0U, 0U}, 2U,
                                     isP010));
    CHECK_FALSE(isP010);
    CHECK(validateDmaBufLayerFormats({kDrmFormatR16, kDrmFormatGr1616, 0U, 0U}, {1U, 1U, 0U, 0U},
                                     2U, isP010));
    CHECK(isP010);

    // Must reject 3-plane YUV420P (both single-layer and 3-layer forms), 1-plane, and mismatched.
    CHECK_FALSE(
        validateDmaBufLayerFormats({kDrmFormatYuv420, 0U, 0U, 0U}, {3U, 0U, 0U, 0U}, 1U, isP010));
    CHECK_FALSE(validateDmaBufLayerFormats({kDrmFormatR8, kDrmFormatR8, kDrmFormatR8, 0U},
                                           {1U, 1U, 1U, 0U}, 3U, isP010));
    CHECK_FALSE(
        validateDmaBufLayerFormats({kDrmFormatR8, 0U, 0U, 0U}, {1U, 0U, 0U, 0U}, 1U, isP010));
    CHECK_FALSE(validateDmaBufLayerFormats({kDrmFormatR8, kDrmFormatR8, 0U, 0U}, {1U, 1U, 0U, 0U},
                                           2U, isP010));
}

TEST_CASE("VideoFrameExchange: allowDmaBuf latch switches decoder to CPU fallback",
          "[screen][decoder]") {
    VideoFrameExchange exchange;
    CHECK(exchange.dmaBufAllowed());
    exchange.setDmaBufAllowed(false);
    CHECK_FALSE(exchange.dmaBufAllowed());
    exchange.clear();
    // Stays disabled after clear() so the same non-DMA-BUF backend does not re-fail.
    CHECK_FALSE(exchange.dmaBufAllowed());
    exchange.setDmaBufAllowed(true);
    CHECK(exchange.dmaBufAllowed());
}

TEST_CASE("ScreenVideoDecoder: 16-error fallback resets behind/decode10us, bumps life, and "
          "triggers fatal failure when ladder is exhausted",
          "[screen][decoder]") {
#if !defined(DISH_HAS_FFMPEG) && !defined(DISH_HAS_OPENH264)
    if (std::getenv("CI") != nullptr) { FAIL("CI build must enable FFmpeg or OpenH264"); }
    SKIP("Neither FFmpeg nor OpenH264 enabled in this build");
#else
    const VideoCapabilities caps = probeVideoCapabilities();
    const ProbedVideoCodec* h264 = caps.find(VideoCodecId::H264);
    if (h264 == nullptr || std::find(h264->backends.begin(), h264->backends.end(),
                                     DecoderBackend::Software) == h264->backends.end()) {
        if (std::getenv("CI") != nullptr) {
            FAIL("H.264 software decoder must be present in CI");
        }
        SKIP("H.264 software decoder not present on this host");
    }

    const std::array<std::uint8_t, 16> corrupt{0x00, 0x00, 0x00, 0x01, 0x67, 0xFF, 0xFF, 0xFF,
                                               0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    // 1. Two-step ladder: 16 corrupt frames trigger fallback, clear stale
    //    behind/decode10us, bump life, and recover on the next backend.
    {
        StreamClock clock;
        DecoderLink link;
        link.behind.store(true, std::memory_order_release);
        link.decode10us.store(1234U, std::memory_order_release);
        VideoFrameExchange exchange;

        std::atomic<int> recoveryWakes{0};
        std::atomic<int> fatalCalls{0};
        struct Ctx {
            std::atomic<int>* wakes;
            std::atomic<int>* fatals;
        } ctx{&recoveryWakes, &fatalCalls};

        ScreenVideoDecoder::Callbacks cbs;
        cbs.context = &ctx;
        cbs.requestRecoveryWake = [](void* c) { static_cast<Ctx*>(c)->wakes->fetch_add(1); };
        cbs.onFatalDecoderFailure = [](void* c) { static_cast<Ctx*>(c)->fatals->fetch_add(1); };

        ScreenVideoDecoder decoder(VideoCodecId::H264,
                                   {DecoderBackend::Software, DecoderBackend::Software}, 60U, link,
                                   clock, exchange, cbs);
        REQUIRE(decoder.start());

        for (std::uint32_t i = 1U; i <= 20U && link.life.load(std::memory_order_acquire) == 0U;
             ++i) {
            const ReadyFrame rf{corrupt.data(),
                                static_cast<std::uint32_t>(corrupt.size()),
                                i,
                                0U,
                                static_cast<std::uint8_t>(i & 0x0FU),
                                true};
            while (link.ready.push(&rf, 1U) == 0U) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            decoder.wake();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (link.life.load(std::memory_order_acquire) == 0U &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(link.life.load(std::memory_order_acquire) >= 1U);
        CHECK_FALSE(link.behind.load(std::memory_order_acquire));
        CHECK(link.decode10us.load(std::memory_order_acquire) == 0U);
        CHECK(recoveryWakes.load() >= 1);
        CHECK(fatalCalls.load() == 0);
        CHECK_FALSE(decoder.failed());

        // Drain any returned slots, then decode a valid keyframe at the new life.
        std::uint8_t returned = 0U;
        while (link.givenBack.pop(&returned, 1U) == 1U) {}
        const auto valid = make16x16H264IPcmFrame(0x80U, 0x60U, 0xA0U);
        const std::uint32_t newLife = link.life.load(std::memory_order_acquire);
        for (std::uint32_t i = 100U; i <= 102U; ++i) {
            const ReadyFrame rf{valid.data(), static_cast<std::uint32_t>(valid.size()), i,
                                newLife,      static_cast<std::uint8_t>(i & 0x0FU),     true};
            REQUIRE(link.ready.push(&rf, 1U) == 1U);
            decoder.wake();
        }
        const auto recoverDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (exchange.frameCount() == 0ULL &&
               std::chrono::steady_clock::now() < recoverDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(exchange.frameCount() >= 1ULL);
        decoder.stop();
    }

    // 2. Single-step ladder: exhausting all backends sets failed() and invokes fatal callback.
    {
        StreamClock clock;
        DecoderLink link;
        VideoFrameExchange exchange;
        std::atomic<int> fatalCalls{0};
        ScreenVideoDecoder::Callbacks cbs;
        cbs.context = &fatalCalls;
        cbs.onFatalDecoderFailure = [](void* c) {
            static_cast<std::atomic<int>*>(c)->fetch_add(1);
        };

        ScreenVideoDecoder decoder(VideoCodecId::H264, {DecoderBackend::Software}, 60U, link, clock,
                                   exchange, cbs);
        REQUIRE(decoder.start());
        for (std::uint32_t i = 1U; i <= 20U && !decoder.failed(); ++i) {
            const ReadyFrame rf{corrupt.data(),
                                static_cast<std::uint32_t>(corrupt.size()),
                                i,
                                0U,
                                static_cast<std::uint8_t>(i & 0x0FU),
                                true};
            while (link.ready.push(&rf, 1U) == 0U && !decoder.failed()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            decoder.wake();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!decoder.failed() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(decoder.failed());
        CHECK(fatalCalls.load() == 1);
        decoder.stop();
    }
#endif
}

TEST_CASE("ScreenMediaSocket + ScreenMediaReceiver: loopback sealed VIDEO + AUDIO transfer",
          "[screen][udp][socket]") {
    REQUIRE(sodium_init() >= 0);

    const int rxSock = openMediaSocket();
    const int txSock = openMediaSocket();
    REQUIRE(rxSock >= 0);
    REQUIRE(txSock >= 0);

    const std::uint16_t rxPort = mediaSocketPort(rxSock);
    const std::uint16_t txPort = mediaSocketPort(txSock);
    REQUIRE(rxPort > 0U);
    REQUIRE(txPort > 0U);

    const auto txPeer = makeIpv4Peer("127.0.0.1", txPort);
    const auto rxPeer = makeIpv4Peer("127.0.0.1", rxPort);
    REQUIRE(txPeer.has_value());
    REQUIRE(rxPeer.has_value());

    PairingKey pairing{};
    pairing.fill(0x22U);
    StreamSalt streamSalt{};
    streamSalt.fill(0x33U);
    ViewerSalt viewerSalt;
    std::fill_n(viewerSalt.data(), viewerSalt.size(), std::uint8_t{0x44U});
    constexpr std::uint32_t kStreamId = 0xCAFEBABEU;

    StreamKeys keys;
    keys.up = deriveMediaKey(pairing, streamSalt, viewerSalt, Direction::ClientToHost, kStreamId);
    keys.down = deriveMediaKey(pairing, streamSalt, viewerSalt, Direction::HostToClient, kStreamId);

    StreamOffer offer;
    offer.streamId = kStreamId;
    offer.cipher = MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 65536U;
    offer.reportEveryFrames = 1U;
    offer.frameIntervalUs = 16'667U;

    StreamClock clock;
    DecoderLink decLink;
    decLink.takesKeyframe.store(true, std::memory_order_release);
    SoundLink sndLink;
    ViewerCounters counters;
    std::atomic<int> framesSignalled{0};
    std::atomic<int> soundSignalled{0};

    struct Context {
        std::atomic<int>* frames;
        std::atomic<int>* sound;
    } ctx{&framesSignalled, &soundSignalled};

    ScreenMediaReceiver::Wakes wakes;
    wakes.context = &ctx;
    wakes.frameReady = [](void* c) { static_cast<Context*>(c)->frames->fetch_add(1); };
    wakes.soundReady = [](void* c) { static_cast<Context*>(c)->sound->fetch_add(1); };

    ScreenMediaReceiver receiver(rxSock, *txPeer, offer, keys, clock, decLink, sndLink, counters,
                                 wakes);
    REQUIRE(receiver.start());

    MediaSeal hostDown;
    REQUIRE(hostDown.arm(MediaCipher::ChaCha20Poly1305, keys.down, kStreamId));

    const std::array<std::uint8_t, 64> payload = {0xDE, 0xAD, 0xBE, 0xEF};
    VideoHeader vh;
    vh.flags = kVideoFlagKeyframe;
    vh.frame = 1U;
    vh.refFrame = 0U;
    vh.frameBytes = static_cast<std::uint32_t>(payload.size());
    vh.dataShards = 1U;
    vh.parityShards = 0U;
    vh.shard = 0U;
    vh.sendTimeUs = 10'000U;
    vh.captureAgeUs = 0U;

    std::array<std::uint8_t, 256> inner{};
    std::array<std::uint8_t, 512> dgram{};
    const std::size_t vInnerLen = encodeVideoHeader(vh, inner);
    REQUIRE(vInnerLen > 0U);
    std::memcpy(inner.data() + vInnerLen, payload.data(), payload.size());
    const std::size_t vDgramLen =
        hostDown.seal(1ULL, inner.data(), vInnerLen + payload.size(), dgram.data());
    REQUIRE(::sendto(txSock, dgram.data(), vDgramLen, 0,
                     reinterpret_cast<const sockaddr*>(&*rxPeer),
                     sizeof(*rxPeer)) == static_cast<ssize_t>(vDgramLen));

    AudioHeader ah;
    ah.seq = 7U;
    ah.sendTimeUs = 10'000U;
    ah.captureAgeUs = 0U;
    const std::array<std::uint8_t, 8> opusStub{0xF8, 0xFF, 0xFE, 0x00, 0x01, 0x02, 0x03, 0x04};
    const std::size_t aInnerLen = encodeAudio(ah, opusStub, std::span<const std::uint8_t>{}, inner);
    REQUIRE(aInnerLen > 0U);
    const std::size_t aDgramLen = hostDown.seal(2ULL, inner.data(), aInnerLen, dgram.data());
    REQUIRE(::sendto(txSock, dgram.data(), aDgramLen, 0,
                     reinterpret_cast<const sockaddr*>(&*rxPeer),
                     sizeof(*rxPeer)) == static_cast<ssize_t>(aDgramLen));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((framesSignalled.load() < 1 || soundSignalled.load() < 1) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    CHECK(framesSignalled.load() >= 1);
    CHECK(soundSignalled.load() >= 1);

    ReadyFrame gotVideo;
    REQUIRE(decLink.ready.pop(&gotVideo, 1U) == 1U);
    CHECK(gotVideo.frame == 1U);
    CHECK(gotVideo.len == payload.size());
    const std::uint8_t slot = gotVideo.slot;
    decLink.givenBack.push(&slot, 1U);

    SoundPacket gotAudio;
    REQUIRE(sndLink.packets.pop(&gotAudio, 1U) == 1U);
    CHECK(gotAudio.seq == 7U);
    CHECK(gotAudio.primaryBytes == opusStub.size());

    receiver.stop();
    ::close(rxSock);
    ::close(txSock);
}

TEST_CASE("ScreenAudioOutput: decodes 5 ms 48 kHz stereo Opus into PlaybackBuffer with zero "
          "underruns",
          "[screen][audio]") {
    int err = 0;
    OpusEncoder* enc =
        opus_encoder_create(static_cast<opus_int32>(kSoundRateHz), static_cast<int>(kSoundChannels),
                            OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc != nullptr);
    REQUIRE(err == OPUS_OK);

    SoundLink link;
    ScreenAudioOutput out(link);
    REQUIRE(out.start(/*headlessManual=*/true));
    CHECK(out.backend() == AudioOutputBackend::ManualTest);

    std::array<std::int16_t, kSoundPacketFrames * kSoundChannels> pcmIn{};
    std::array<std::uint8_t, 512> encoded{};
    for (std::uint32_t seq = 1U; seq <= 8U; ++seq) {
        for (std::size_t i = 0; i < kSoundPacketFrames; ++i) {
            const double t = static_cast<double>(((seq - 1U) * kSoundPacketFrames) + i) / 48'000.0;
            const auto sample =
                static_cast<std::int16_t>(std::sin(2.0 * 3.14159265 * 440.0 * t) * 12000.0);
            pcmIn[(i * 2U) + 0U] = sample;
            pcmIn[(i * 2U) + 1U] = sample;
        }
        const int encLen = opus_encode(enc, pcmIn.data(), static_cast<int>(kSoundPacketFrames),
                                       encoded.data(), static_cast<opus_int32>(encoded.size()));
        REQUIRE(encLen > 0);
        SoundPacket pkt;
        pkt.seq = seq;
        pkt.sendTimeUs = seq * 5'000U;
        pkt.primaryBytes = static_cast<std::uint16_t>(encLen);
        pkt.previousBytes = 0U;
        std::memcpy(pkt.bytes.data(), encoded.data(), static_cast<std::size_t>(encLen));
        REQUIRE(link.packets.push(&pkt, 1U) == 1U);
        out.wake();
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (link.packets.depth() > 0U && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));

    std::array<std::int16_t, kSoundPacketFrames * kSoundChannels> pcmOut{};
    bool sawNonZero = false;
    for (int f = 0; f < 3; ++f) {
        out.pullSamples(pcmOut.data(), kSoundPacketFrames);
        for (const std::int16_t s : pcmOut) {
            if (s != 0) {
                sawNonZero = true;
                break;
            }
        }
    }
    CHECK(sawNonZero);
    CHECK(out.underruns() == 0U);

    out.stop();
    opus_encoder_destroy(enc);
}

TEST_CASE("ScreenMpris: metadata exposes 'PC sound' / 'Dish' with zero PC name and wires actions",
          "[screen][mpris]") {
    const QVariantMap meta = ScreenMpris::buildMetadata();
    CHECK(meta.value(QStringLiteral("xesam:title")).toString() == QStringLiteral("PC sound"));
    CHECK(meta.value(QStringLiteral("xesam:artist")).toStringList() ==
          QStringList{QStringLiteral("Dish")});
    CHECK(ScreenMpris::playbackStatusString(MprisSoundState::Playing) == QStringLiteral("Playing"));
    CHECK(ScreenMpris::playbackStatusString(MprisSoundState::Paused) == QStringLiteral("Paused"));

    int plays = 0;
    int pauses = 0;
    int raises = 0;
    ScreenMpris mpris(ScreenMpris::Callbacks{
        [&] { ++plays; },
        [&] { ++pauses; },
        [&] { ++raises; },
    });
    mpris.handlePlay();
    CHECK(plays == 1);
    mpris.handlePause();
    CHECK(pauses == 1);
    mpris.handleStop();
    CHECK(pauses == 2);
    mpris.handleRaise();
    CHECK(raises == 1);
}

TEST_CASE("KeepAwake: screen picture holds display regardless of prefs and lapses after 10 min",
          "[screen][wake]") {
    using namespace dish::reducer;
    using namespace dish::composer;

    CHECK(screenPictureAwakeAt(true, true, 1'000, 1'000 + kScreenPictureStillLapseMs - 1));
    CHECK_FALSE(screenPictureAwakeAt(true, true, 1'000, 1'000 + kScreenPictureStillLapseMs));
    CHECK_FALSE(screenPictureAwakeAt(false, true, 1'000, 1'000));
    CHECK_FALSE(screenPictureAwakeAt(true, false, 1'000, 1'000));

    KeepAwakePreferences offPrefs;
    offPrefs.mode = KeepAwakeMode::Off;
    offPrefs.keepDisplayAwake = false;
    CHECK(deriveKeepAwakeReach(offPrefs, 0, false, /*screenPictureAwake=*/true) ==
          KeepAwakeReach::SystemAndDisplay);
    CHECK(deriveKeepAwakeReach(offPrefs, 0, false, /*screenPictureAwake=*/false) ==
          KeepAwakeReach::None);

    dish::arch::Observable<int> slotCount(0);
    dish::arch::Observable<bool> active(false);
    dish::arch::Observable<KeepAwakePreferences> prefs(offPrefs);
    dish::arch::Observable<bool> picAwake(false);
    WakeStateComposer composer(slotCount, active, prefs, picAwake);
    CHECK(composer.state().value().reach == KeepAwakeReach::None);

    picAwake.set(true);
    CHECK(composer.state().value().reach == KeepAwakeReach::SystemAndDisplay);

    picAwake.set(false);
    CHECK(composer.state().value().reach == KeepAwakeReach::None);
}
