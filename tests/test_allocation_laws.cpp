// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation hot-path ratchet (DishAllocLawTests): overrides global
// operator new/delete with a thread-local counter and verifies ZERO steady-state
// heap allocations across every hot-path kernel:
//   1. Protocol 6 LaneReceiver (video + audio datagram ingest & feedback)
//   2. Protocol 6 SoundDecoder + PlaybackBuffer (5 ms Opus decode + audio pull)
//   3. VideoFrameExchange triple-buffered beginWrite/publishWrite/acquireLatest/publishClear
//   4. Moonlight ControlCipher AES-128-GCM seal/open
//   5. AudioJitterWindow out-of-order push/drain (fixed std::array slot storage)
//   6. SpeakerPlayoutEngine steady-state decode & 4-ch haptic spread (zero per-frame vectors)
//   7. USB raw-HID report parsers & output report builders
//   8. SatelliteClient lock-free TX enqueue (sendInputReport / sendMotion / sendTouchpad / mic)

#include "Network/SatelliteClient.h"
#include "core/audio/AudioCodec.h"
#include "core/audio/AudioJitter.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControlCipher.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "source/audio/AudioDeviceGateway.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/screen/VideoFrameSurface.h"

#include <catch2/catch_test_macros.hpp>
#include <opus/opus.h>
#include <sodium.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <vector>

namespace {

thread_local bool g_countAllocs = false;
thread_local std::uint64_t g_allocCount = 0U;

void* trackedAlloc(std::size_t size) {
    if (g_countAllocs) { ++g_allocCount; }
    const std::size_t bytes = size == 0U ? 1U : size;
    void* ptr = std::malloc(bytes);
    if (ptr == nullptr) { throw std::bad_alloc(); }
    return ptr;
}

void* trackedAlignedAlloc(std::size_t size, std::size_t align) {
    if (g_countAllocs) { ++g_allocCount; }
    const std::size_t effectiveAlign = align < sizeof(void*) ? sizeof(void*) : align;
    const std::size_t bytes = size == 0U ? effectiveAlign : size;
    void* ptr = nullptr;
    if (::posix_memalign(&ptr, effectiveAlign, bytes) != 0 || ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

class ZeroAllocScope {
  public:
    ZeroAllocScope() noexcept {
        prevCounting_ = g_countAllocs;
        prevCount_ = g_allocCount;
        g_allocCount = 0U;
        g_countAllocs = true;
    }

    ~ZeroAllocScope() noexcept {
        g_countAllocs = prevCounting_;
        g_allocCount = prevCount_;
    }

    ZeroAllocScope(const ZeroAllocScope&) = delete;
    ZeroAllocScope& operator=(const ZeroAllocScope&) = delete;

    std::uint64_t count() const noexcept { return g_allocCount; }

  private:
    bool prevCounting_ = false;
    std::uint64_t prevCount_ = 0U;
};

class NoAllocAudioGateway final : public dish::source::audio::AudioDeviceGateway {
  public:
    std::vector<std::string> captureDeviceNames() override { return {}; }
    std::vector<std::string> playbackDeviceNames() override { return {"DualSense Wireless"}; }
    int playbackDeviceChannels(const std::string&) override { return 4; }

    int openCapture(const std::string&,
                    std::function<void(const std::int16_t*, std::size_t)>) override {
        return dish::source::audio::kNoAudioDevice;
    }
    void closeCapture(int) override {}

    int openPlayback(const std::string&, int) override { return nextHandle_++; }
    void closePlayback(int) override {}
    bool queuePlayback(int, const std::int16_t*, std::size_t sampleCount) override {
        queuedBytes_ += sampleCount * sizeof(std::int16_t);
        ++queuedCalls_;
        return true;
    }
    std::size_t queuedPlaybackBytes(int) override {
        // Keep queue depth steady inside the engine's cushion window so
        // steady-state frames queue without hitting cap drop or underrun.
        return 3840U;
    }
    void resumePlayback(int) override {}

    std::uint64_t queuedCalls() const noexcept { return queuedCalls_; }

  private:
    int nextHandle_ = 1;
    std::size_t queuedBytes_ = 0U;
    std::uint64_t queuedCalls_ = 0U;
};

class NoAllocAudioDecoder final : public dish::audio::IAudioDecoder {
  public:
    std::size_t decode(const std::uint8_t*, std::size_t, std::int16_t* pcmOut,
                       std::size_t maxFrames) override {
        const auto target = static_cast<std::size_t>(dish::proto::kAudioFrameSamples);
        const std::size_t frames = maxFrames < target ? maxFrames : target;
        std::memset(pcmOut, 0, frames * 2U * sizeof(std::int16_t));
        return frames;
    }
    std::size_t conceal(std::int16_t* pcmOut, std::size_t maxFrames) override {
        return decode(nullptr, 0U, pcmOut, maxFrames);
    }
    std::size_t decodeFec(const std::uint8_t* opus, std::size_t opusLen, std::int16_t* pcmOut,
                          std::size_t maxFrames) override {
        return decode(opus, opusLen, pcmOut, maxFrames);
    }
};

} // namespace

void* operator new(std::size_t size) { return trackedAlloc(size); }
void* operator new[](std::size_t size) { return trackedAlloc(size); }
void* operator new(std::size_t size, std::align_val_t align) {
    return trackedAlignedAlloc(size, static_cast<std::size_t>(align));
}
void* operator new[](std::size_t size, std::align_val_t align) {
    return trackedAlignedAlloc(size, static_cast<std::size_t>(align));
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }

TEST_CASE("alloc law 1: Protocol 6 LaneReceiver performs zero steady-state heap allocations",
          "[alloc][laws][screen]") {
    namespace scr = dish::screen;
    REQUIRE(sodium_init() >= 0);

    scr::PairingKey pairing{};
    pairing.fill(0x5AU);
    scr::StreamSalt streamSalt{};
    streamSalt.fill(0x33U);
    scr::ViewerSalt viewerSalt;
    std::fill_n(viewerSalt.data(), viewerSalt.size(), std::uint8_t{0x77U});
    constexpr std::uint32_t kStreamId = 0x10203040U;

    scr::StreamKeys keys;
    keys.up = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::ClientToHost,
                                  kStreamId);
    keys.down = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::HostToClient,
                                    kStreamId);

    scr::StreamOffer offer{};
    offer.streamId = kStreamId;
    offer.cipher = scr::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 128U * 1024U;
    offer.reportEveryFrames = 1U;
    offer.frameIntervalUs = 16'667U;

    scr::MediaSeal downSeal;
    REQUIRE(downSeal.arm(offer.cipher, keys.down, offer.streamId));

    scr::DecoderLink decoderLink;
    decoderLink.takesKeyframe.store(true, std::memory_order_release);
    scr::SoundLink soundLink;
    scr::ViewerCounters counters;
    std::uint64_t sentUp = 0U;

    scr::LanePort port{};
    port.context = &sentUp;
    port.send = [](void* ctx, const std::uint8_t*, std::size_t) noexcept {
        ++(*static_cast<std::uint64_t*>(ctx));
    };
    port.frameReady = [](void*) noexcept {};
    port.soundReady = [](void*) noexcept {};

    scr::LaneReceiver lane(offer, keys, decoderLink, soundLink, counters, port);
    REQUIRE(lane.isArmed());

    std::array<std::uint8_t, 1600> wire{};
    std::array<std::uint8_t, 256> inner{};
    std::array<std::uint8_t, 32> fakePayload{};
    fakePayload.fill(0xAAU);
    std::uint64_t pktNum = 1U;

    auto sendOne = [&](std::uint32_t frame, std::uint64_t nowUs) {
        scr::VideoHeader hdr{};
        hdr.flags = frame == 1U ? scr::kVideoFlagKeyframe : 0U;
        hdr.frame = frame;
        hdr.refFrame = frame == 1U ? 0U : (frame - 1U);
        hdr.frameBytes = static_cast<std::uint32_t>(fakePayload.size());
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = static_cast<std::uint32_t>(nowUs);
        hdr.captureAgeUs = 0U;
        const std::size_t off = scr::encodeVideoHeader(hdr, inner);
        std::memcpy(inner.data() + off, fakePayload.data(), fakePayload.size());
        const std::size_t wireLen =
            downSeal.seal(pktNum++, inner.data(), off + fakePayload.size(), wire.data());
        lane.onDatagram(wire.data(), wireLen, nowUs);

        scr::ReadyFrame ready;
        while (decoderLink.ready.pop(&ready, 1U) == 1U) {
            const std::uint8_t slot = ready.slot;
            decoderLink.givenBack.push(&slot, 1U);
        }
        lane.settle(nowUs + 1000U);
    };

    // Warmup frame outside guard.
    sendOne(1U, 100'000ULL);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t f = 2U; f <= 101U; ++f) {
            sendOne(f, 100'000ULL + static_cast<std::uint64_t>(f) * 16'667ULL);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(sentUp > 0U);
}

TEST_CASE("alloc law 2: Protocol 6 SoundDecoder and PlaybackBuffer perform zero steady-state "
          "heap allocations",
          "[alloc][laws][screen][audio]") {
    namespace scr = dish::screen;

    scr::PlaybackBuffer buffer;
    scr::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    int err = 0;
    OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(scr::kSoundRateHz),
                                           static_cast<int>(scr::kSoundChannels),
                                           OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc != nullptr);
    REQUIRE(err == OPUS_OK);

    std::array<std::int16_t, scr::kSoundPacketFrames * scr::kSoundChannels> pcmIn{};
    std::array<std::int16_t, scr::kSoundPacketFrames * scr::kSoundChannels> pcmOut{};
    std::array<std::uint8_t, 256> encoded{};
    const int encLen = opus_encode(enc, pcmIn.data(), static_cast<int>(scr::kSoundPacketFrames),
                                   encoded.data(), static_cast<opus_int32>(encoded.size()));
    REQUIRE(encLen > 0);

    scr::SoundPacket pkt{};
    pkt.seq = 1U;
    pkt.sendTimeUs = 5000U;
    pkt.primaryBytes = static_cast<std::uint16_t>(encLen);
    pkt.previousBytes = 0U;
    std::memcpy(pkt.bytes.data(), encoded.data(), static_cast<std::size_t>(encLen));

    // Warmup decode + pull.
    decoder.take(pkt);
    buffer.play(pcmOut.data(), scr::kSoundPacketFrames);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t seq = 2U; seq <= 120U; ++seq) {
            pkt.seq = seq;
            pkt.sendTimeUs = seq * 5000U;
            decoder.take(pkt);
            buffer.play(pcmOut.data(), scr::kSoundPacketFrames);
        }
        allocs = guard.count();
    }

    opus_encoder_destroy(enc);
    CHECK(allocs == 0U);
}

TEST_CASE("alloc law 3: VideoFrameExchange triple-buffer publish, acquire, and publishClear "
          "perform zero steady-state heap allocations",
          "[alloc][laws][screen]") {
    namespace sscr = dish::source::screen;
    sscr::VideoFrameExchange exchange;

    // Pre-size all 3 triple-buffer slots during startup warmup (mirrors
    // ScreenVideoDecoder's recycled slot vectors).
    for (int i = 0; i < 4; ++i) {
        sscr::VideoFrame& dst = exchange.beginWrite();
        dst.width = 64U;
        dst.height = 64U;
        dst.yStride = 64U;
        dst.uvStride = 64U;
        dst.yPlane.assign(64U * 64U, 0x80U);
        dst.uvPlane.assign(64U * 32U, 0x80U);
        exchange.publishWrite(600U, 2U);
        static_cast<void>(exchange.acquireLatest());
    }

    std::uint64_t allocs = 0U;
    std::uint64_t seen = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t i = 1U; i <= 200U; ++i) {
            sscr::VideoFrame& dst = exchange.beginWrite();
            dst.frameId = i;
            dst.width = 64U;
            dst.height = 64U;
            dst.yStride = 64U;
            dst.uvStride = 64U;
            dst.yPlane[0] = static_cast<std::uint8_t>(i & 0xFFU);
            exchange.publishWrite(600U, 2U);
            const sscr::VideoFrame* f = exchange.acquireLatest();
            if (f != nullptr && f->width == 64U) { ++seen; }
        }
        exchange.publishClear();
        static_cast<void>(exchange.acquireLatest());
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(seen == 200U);
    CHECK(exchange.acquireLatest() == nullptr);
}

TEST_CASE("alloc law 4: Moonlight ControlCipher performs zero steady-state heap allocations",
          "[alloc][laws][moonlight]") {
    const std::array<std::uint8_t, 16> key = {0x10U, 0x21U, 0x32U, 0x43U, 0x54U, 0x65U,
                                              0x76U, 0x87U, 0x98U, 0xA9U, 0xBAU, 0xCBU,
                                              0xDCU, 0xEDU, 0xFEU, 0x0FU};
    dish::mooncrypto::ControlCipher cipher;
    REQUIRE(cipher.setKey(key));

    const std::array<std::uint8_t, 32> plaintext{0x0CU, 0x00U, 0x1CU, 0x00U, 0x01U, 0x02U};
    std::array<std::uint8_t, 32 + dish::mooncrypto::ControlCipher::kOverhead> sealed{};
    std::array<std::uint8_t, 64> opened{};

    // Warmup one round-trip outside the guard.
    const std::size_t warmLen = cipher.seal(1U, plaintext.data(), plaintext.size(), sealed.data());
    REQUIRE(warmLen > plaintext.size());
    const auto warmOpen = cipher.open(sealed.data(), warmLen, opened.data(), opened.size());
    REQUIRE(warmOpen.has_value());
    REQUIRE(*warmOpen == plaintext.size());

    std::uint64_t allocs = 0U;
    std::size_t verified = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t seq = 2U; seq <= 200U; ++seq) {
            const std::size_t sLen =
                cipher.seal(seq, plaintext.data(), plaintext.size(), sealed.data());
            if (sLen == 0U) { break; }
            const auto oLen = cipher.open(sealed.data(), sLen, opened.data(), opened.size());
            if (oLen.has_value() && *oLen == plaintext.size()) { ++verified; }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(verified == 199U);
}

TEST_CASE("alloc law 5: AudioJitterWindow performs zero steady-state heap allocations",
          "[alloc][laws][audio]") {
    dish::audio::AudioJitterWindow jitter;
    const std::array<std::uint8_t, 80> packet{0xF8U, 0x01U, 0x02U, 0x03U};

    static_cast<void>(jitter.push(1U, packet.data(), packet.size()));

    std::uint64_t allocs = 0U;
    std::uint32_t emitted = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint16_t seq = 2U; seq <= 200U; seq = static_cast<std::uint16_t>(seq + 2U)) {
            const auto r1 =
                jitter.push(static_cast<std::uint16_t>(seq + 1U), packet.data(), packet.size());
            const auto r2 = jitter.push(seq, packet.data(), packet.size());
            emitted += static_cast<std::uint32_t>(r1.count + r2.count);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(emitted >= 190U);
}

TEST_CASE("alloc law 6: SpeakerPlayoutEngine performs zero steady-state heap allocations on "
          "stereo speaker and 4-ch haptic lanes",
          "[alloc][laws][audio]") {
    using namespace dish::source::audio;
    NoAllocAudioGateway gw;
    SpeakerPlayoutEngine engine(
        &gw,
        []() -> std::unique_ptr<dish::audio::IAudioDecoder> {
            return std::make_unique<NoAllocAudioDecoder>();
        },
        PlayoutDispatch::Inline);

    const std::string connId = "mid:alloc-law-pc";
    SpeakerVoiceTarget speakerTarget;
    speakerTarget.connectionId = connId;
    speakerTarget.controllerIndex = 0;
    speakerTarget.slotId = "slot-0";
    speakerTarget.playbackDeviceName = "DualSense Wireless";
    speakerTarget.lane = PlayoutLane::Speaker;
    speakerTarget.deviceChannels = 4;

    SpeakerVoiceTarget hapticTarget = speakerTarget;
    hapticTarget.lane = PlayoutLane::Haptic;

    engine.reconcile({speakerTarget, hapticTarget});
    REQUIRE(engine.playingFor("slot-0", PlayoutLane::Speaker));
    REQUIRE(engine.playingFor("slot-0", PlayoutLane::Haptic));

    const std::array<std::uint8_t, 40> opus{0xF8U, 0x11U, 0x22U};
    // Warmup both lanes past start cushion.
    for (std::uint16_t seq = 1U; seq <= 4U; ++seq) {
        engine.deliver(connId, 0, PlayoutLane::Speaker, seq, opus.data(), opus.size());
        engine.deliver(connId, 0, PlayoutLane::Haptic, seq, opus.data(), opus.size());
    }
    const std::uint64_t callsBefore = gw.queuedCalls();

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint16_t seq = 5U; seq <= 104U; ++seq) {
            engine.deliver(connId, 0, PlayoutLane::Speaker, seq, opus.data(), opus.size());
            engine.deliver(connId, 0, PlayoutLane::Haptic, seq, opus.data(), opus.size());
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(gw.queuedCalls() > callsBefore);
}

TEST_CASE("alloc law 7: USB raw-HID report parsers and output builders perform zero heap "
          "allocations",
          "[alloc][laws][usb]") {
    std::array<std::uint8_t, 64> dsIn{};
    dsIn[0] = 0x01U;
    dsIn[1] = 0x80U;
    dsIn[2] = 0x80U;
    dsIn[3] = 0x80U;
    dsIn[4] = 0x80U;

    std::array<std::uint8_t, 64> ds4In{};
    ds4In[0] = 0x01U;
    ds4In[1] = 0x80U;
    ds4In[2] = 0x80U;

    dish::input::usbparse::ParsedReport parsed{};
    dish::input::usbparse::StickAutoRangeState stickState{};
    dish::input::usbout::FeedbackState fb{};
    std::array<std::uint8_t, dish::input::usbout::kMaxOutputReportBytes> outBuf{};

    std::uint64_t allocs = 0U;
    std::size_t lastLen = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 200; ++i) {
            dsIn[1] = static_cast<std::uint8_t>(i & 0xFF);
            static_cast<void>(dish::input::usbparse::decodeDualSense(dsIn.data(), dsIn.size(),
                                                                     parsed, stickState));
            static_cast<void>(dish::input::usbparse::decodeDualShock4(ds4In.data(), ds4In.size(),
                                                                      parsed, stickState));
            lastLen = dish::input::usbout::buildRumbleReport(
                dish::input::usbparse::HidParser::DualSense, fb, 0x4000U, 0x2000U,
                static_cast<std::uint8_t>(i & 0x0F), outBuf.data(), outBuf.size());
            lastLen = dish::input::usbout::buildLightbarReport(
                dish::input::usbparse::HidParser::DualSense, fb, 0x10U, 0x80U, 0xFFU, outBuf.data(),
                outBuf.size());
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(lastLen > 0U);
}

TEST_CASE("alloc law 8: SatelliteClient lock-free TX enqueue performs zero steady-state heap "
          "allocations",
          "[alloc][laws][net]") {
    REQUIRE(sodium_init() >= 0);
    dish::net::SatelliteClient client;
    REQUIRE(client.openSocket("127.0.0.1", 9876));

    const std::array<std::uint8_t, 4> token{0x0AU, 0x0BU, 0x0CU, 0x0DU};
    std::array<std::uint8_t, 32> key{};
    key.fill(0x42U);
    client.setConnectionParams(token, key, dish::proto::kProtocolVersion);

    const std::array<std::uint8_t, 40> micOpus{0xF8U, 0x01U, 0x02U};
    // Warmup one enqueue of each report kind.
    client.sendReport(0, 0x1000U, 0U, 0U, 100, -100, 0, 0, 0U);
    client.sendMicAudio(0, 1U, micOpus.data(), micOpus.size());

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 200; ++i) {
            client.sendReport(0, static_cast<std::uint16_t>(i), 0U, 0U,
                              static_cast<std::int16_t>(i * 10), 0, 0, 0, 0U);
            client.sendMotion(0, 10, 20, 30, 0, 0, 8192, 1000U);
            client.sendMicAudio(0, static_cast<std::uint16_t>(i + 2), micOpus.data(),
                                micOpus.size());
        }
        allocs = guard.count();
    }

    client.closeSocket();
    CHECK(allocs == 0U);
}
