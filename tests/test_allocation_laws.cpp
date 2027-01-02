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
//   8. SatelliteClient seal and send (sendReport / sendMotion / sendMicAudio)

#include "Network/SatelliteClient.h"
#include "MoonlightLoopbackPeer.h"
#include "core/audio/AudioCodec.h"
#include "core/audio/AudioJitter.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControlCipher.h"
#include "core/moonlight/MoonlightRtp.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardRebuild.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerIdentity.h"
#include "core/Bits.h"
#include "core/screen/ViewerLink.h"
#include "source/audio/AudioDeviceGateway.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/input/GamepadNavBridge.h"
#include "source/screen/VideoFrameSurface.h"

#include <arpa/inet.h>
#include <catch2/catch_test_macros.hpp>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <opus/opus.h>
#include <opus/opus_multistream.h>
#include <sodium.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

thread_local bool g_countAllocs = false;
thread_local std::uint64_t g_allocCount = 0U;
std::atomic<bool> g_countAllThreads{false};
std::atomic<std::uint64_t> g_globalAllocCount{0U};

void* trackedAlloc(std::size_t size) {
    if (g_countAllocs) { ++g_allocCount; }
    if (g_countAllThreads.load(std::memory_order_relaxed)) {
        g_globalAllocCount.fetch_add(1U, std::memory_order_relaxed);
    }
    const std::size_t bytes = size == 0U ? 1U : size;
    void* ptr = std::malloc(bytes);
    if (ptr == nullptr) { throw std::bad_alloc(); }
    return ptr;
}

void* trackedAlignedAlloc(std::size_t size, std::size_t align) {
    if (g_countAllocs) { ++g_allocCount; }
    if (g_countAllThreads.load(std::memory_order_relaxed)) {
        g_globalAllocCount.fetch_add(1U, std::memory_order_relaxed);
    }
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

// Counts allocations across ALL threads (including background worker/TX threads)
// during steady-state execution.
class ProcessZeroAllocScope {
  public:
    ProcessZeroAllocScope() noexcept {
        g_globalAllocCount.store(0U, std::memory_order_seq_cst);
        g_countAllThreads.store(true, std::memory_order_seq_cst);
    }

    ~ProcessZeroAllocScope() noexcept { g_countAllThreads.store(false, std::memory_order_seq_cst); }

    ProcessZeroAllocScope(const ProcessZeroAllocScope&) = delete;
    ProcessZeroAllocScope& operator=(const ProcessZeroAllocScope&) = delete;

    std::uint64_t count() const noexcept {
        return g_globalAllocCount.load(std::memory_order_seq_cst);
    }
};

int bindLoopbackUdp(std::uint16_t& portOut) noexcept {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) { return -1; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(fd);
        return -1;
    }
    portOut = ntohs(addr.sin_port);
    timeval rtv{};
    rtv.tv_sec = 0;
    rtv.tv_usec = 50'000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
    return fd;
}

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
        queuedBytes_.fetch_add(sampleCount * sizeof(std::int16_t), std::memory_order_relaxed);
        queuedCalls_.fetch_add(1U, std::memory_order_release);
        return true;
    }
    std::size_t queuedPlaybackBytes(int) override {
        // Keep queue depth steady inside the engine's cushion window so
        // steady-state frames queue without hitting cap drop or underrun.
        return 3840U;
    }
    void resumePlayback(int) override {}

    std::uint64_t queuedCalls() const noexcept {
        return queuedCalls_.load(std::memory_order_acquire);
    }

  private:
    int nextHandle_ = 1;
    std::atomic<std::size_t> queuedBytes_{0U};
    std::atomic<std::uint64_t> queuedCalls_{0U};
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
    std::array<std::uint8_t, 1444> inner{};
    constexpr std::uint16_t kDataShards = 3U;
    constexpr std::uint16_t kParityShards = 1U;
    constexpr std::size_t kShardBytes = 64U;
    std::array<std::uint8_t, kDataShards * kShardBytes> frameData{};
    for (std::size_t i = 0; i < frameData.size(); ++i) {
        frameData[i] = static_cast<std::uint8_t>((i * 17U + 3U) & 0xFFU);
    }
    std::array<std::uint8_t, kShardBytes> parityShard{};
    scr::computeParityRow(frameData.data(), kShardBytes, kDataShards, 0U, parityShard.data(),
                          kShardBytes);
    const std::array<std::uint8_t, 24> audioOpus{0xF8U, 0x11U, 0x22U, 0x33U};
    std::uint64_t pktNum = 1U;
    std::uint32_t audioSeq = 1U;
    std::uint64_t rebuiltFrames = 0U;
    std::uint64_t soundPackets = 0U;

    auto sendMultiShardFecAndAudio = [&](std::uint32_t frame, std::uint64_t nowUs) {
        // Send data shards 0 and 2, intentionally drop shard 1, and send parity shard 3
        // so LaneReceiver exercises multi-shard reassembly + GF(256) FEC reconstruction.
        const std::array<std::uint16_t, 3> sentShards = {0U, 2U, 3U};
        for (const std::uint16_t shardIdx : sentShards) {
            scr::VideoHeader hdr{};
            hdr.flags = frame == 1U ? scr::kVideoFlagKeyframe : 0U;
            hdr.frame = frame;
            hdr.refFrame = frame == 1U ? 0U : (frame - 1U);
            hdr.frameBytes = static_cast<std::uint32_t>(frameData.size());
            hdr.dataShards = kDataShards;
            hdr.parityShards = kParityShards;
            hdr.shard = shardIdx;
            hdr.sendTimeUs = static_cast<std::uint32_t>(nowUs);
            hdr.captureAgeUs = 0U;
            const std::size_t off = scr::encodeVideoHeader(hdr, inner);
            const std::uint8_t* shardSrc = shardIdx < kDataShards
                                               ? (frameData.data() + (shardIdx * kShardBytes))
                                               : parityShard.data();
            std::memcpy(inner.data() + off, shardSrc, kShardBytes);
            const std::size_t wireLen =
                downSeal.seal(pktNum++, inner.data(), off + kShardBytes, wire.data());
            lane.onDatagram(wire.data(), wireLen, nowUs);
        }

        // Also ingest a sealed audio datagram alongside video.
        scr::AudioHeader aHdr{};
        aHdr.seq = audioSeq++;
        aHdr.sendTimeUs = static_cast<std::uint32_t>(nowUs);
        aHdr.captureAgeUs = 0U;
        const std::size_t audioInnerLen =
            scr::encodeAudio(aHdr, audioOpus, std::span<const std::uint8_t>{}, inner);
        const std::size_t audioWireLen =
            downSeal.seal(pktNum++, inner.data(), audioInnerLen, wire.data());
        lane.onDatagram(wire.data(), audioWireLen, nowUs + 500U);

        scr::ReadyFrame ready;
        while (decoderLink.ready.pop(&ready, 1U) == 1U) {
            ++rebuiltFrames;
            const std::uint8_t slot = ready.slot;
            decoderLink.givenBack.push(&slot, 1U);
        }
        scr::SoundPacket sp;
        while (soundLink.packets.pop(&sp, 1U) == 1U) { ++soundPackets; }
        lane.settle(nowUs + 1000U);
    };

    // Warmup frame outside guard.
    sendMultiShardFecAndAudio(1U, 100'000ULL);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t f = 2U; f <= 101U; ++f) {
            sendMultiShardFecAndAudio(f, 100'000ULL + static_cast<std::uint64_t>(f) * 16'667ULL);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(rebuiltFrames == 101U);
    CHECK(soundPackets == 101U);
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

    // Warmup decode + pull across 2.0, 5.1, and 7.1 real Opus multistream banks.
    constexpr std::array<unsigned char, 6> kMap51 = {0U, 1U, 4U, 5U, 2U, 3U};
    constexpr std::array<unsigned char, 8> kMap71 = {0U, 1U, 6U, 7U, 4U, 5U, 2U, 3U};
    OpusMSEncoder* enc51 =
        opus_multistream_encoder_create(static_cast<opus_int32>(scr::kSoundRateHz), 6, 4, 2,
                                        kMap51.data(), OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc51 != nullptr);
    REQUIRE(err == OPUS_OK);
    OpusMSEncoder* enc71 =
        opus_multistream_encoder_create(static_cast<opus_int32>(scr::kSoundRateHz), 8, 5, 3,
                                        kMap71.data(), OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc71 != nullptr);
    REQUIRE(err == OPUS_OK);

    std::array<std::int16_t, scr::kSoundPacketFrames * 8U> pcmSurroundIn{};
    std::array<std::int16_t, scr::kSoundPacketFrames * 8U> pcmSurroundOut{};
    std::array<std::uint8_t, 512> enc51Buf{};
    std::array<std::uint8_t, 512> enc71Buf{};
    const int enc51Len = opus_multistream_encode(
        enc51, pcmSurroundIn.data(), static_cast<int>(scr::kSoundPacketFrames), enc51Buf.data(),
        static_cast<opus_int32>(enc51Buf.size()));
    const int enc71Len = opus_multistream_encode(
        enc71, pcmSurroundIn.data(), static_cast<int>(scr::kSoundPacketFrames), enc71Buf.data(),
        static_cast<opus_int32>(enc71Buf.size()));
    REQUIRE(enc51Len > 0);
    REQUIRE(enc71Len > 0);

    scr::SoundPacket pkt51{};
    pkt51.channels = 6U;
    pkt51.primaryBytes = static_cast<std::uint16_t>(enc51Len);
    std::memcpy(pkt51.bytes.data(), enc51Buf.data(), static_cast<std::size_t>(enc51Len));

    scr::SoundPacket pkt71{};
    pkt71.channels = 8U;
    pkt71.primaryBytes = static_cast<std::uint16_t>(enc71Len);
    std::memcpy(pkt71.bytes.data(), enc71Buf.data(), static_cast<std::size_t>(enc71Len));

    pkt.channels = 2U;
    decoder.take(pkt);
    buffer.play(pcmOut.data(), scr::kSoundPacketFrames);

    // Live 8 -> 6 -> 2 -> 8 Opus multistream switching MUST perform ZERO allocations!
    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        constexpr std::array<std::size_t, 4> kSeqChannels = {8U, 6U, 2U, 8U};
        std::uint32_t seq = 2U;
        for (const std::size_t ch : kSeqChannels) {
            buffer.setChannels(ch);
            static_cast<void>(decoder.reconfigureChannels(ch));
            scr::SoundPacket& activePkt = (ch == 8U) ? pkt71 : (ch == 6U ? pkt51 : pkt);
            for (int i = 0; i < 30; ++i) {
                activePkt.seq = seq++;
                activePkt.sendTimeUs = seq * 5000U;
                decoder.take(activePkt);
                buffer.play(pcmSurroundOut.data(), scr::kSoundPacketFrames);
            }
        }
        allocs = guard.count();
    }

    opus_multistream_encoder_destroy(enc71);
    opus_multistream_encoder_destroy(enc51);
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

    // Also verify PlayoutDispatch::Worker (MpscQueue + WorkerWake + real libopus
    // OpusStreamDecoder + 4-ch haptic spread) performs ZERO allocations across
    // BOTH the caller thread and the Playout worker thread.
    int encErr = 0;
    OpusEncoder* enc =
        opus_encoder_create(dish::proto::kAudioSampleRateHz, dish::proto::kAudioSpeakerChannels,
                            OPUS_APPLICATION_RESTRICTED_LOWDELAY, &encErr);
    REQUIRE(enc != nullptr);
    REQUIRE(encErr == OPUS_OK);
    std::array<std::int16_t, static_cast<std::size_t>(dish::proto::kAudioFrameSamples) *
                                 static_cast<std::size_t>(dish::proto::kAudioSpeakerChannels)>
        pcmIn{};
    std::array<std::uint8_t, 256> realOpus{};
    const int realOpusLen = opus_encode(enc, pcmIn.data(), dish::proto::kAudioFrameSamples,
                                        realOpus.data(), static_cast<opus_int32>(realOpus.size()));
    opus_encoder_destroy(enc);
    REQUIRE(realOpusLen > 0);

    NoAllocAudioGateway workerGw;
    SpeakerPlayoutEngine workerEngine(&workerGw, {}, PlayoutDispatch::Worker);
    workerEngine.reconcile({speakerTarget, hapticTarget});
    REQUIRE(workerEngine.playingFor("slot-0", PlayoutLane::Speaker));
    REQUIRE(workerEngine.playingFor("slot-0", PlayoutLane::Haptic));

    // Warmup both lanes on worker_ before starting global allocation guard,
    // pacing against kPlayoutPendingFrames (8) so a fast Release producer never
    // overflows the bounded queue before the worker drains. AudioJitterWindow
    // emits in-order packets immediately (0-frame hold), so each iteration
    // (Speaker + Haptic) produces 2 queued calls and seq 1..6 drains all 12
    // frames deterministically before ProcessZeroAllocScope arms.
    const auto warmDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    std::uint64_t warmExpected = 0U;
    for (std::uint16_t seq = 1U; seq <= 6U; ++seq) {
        workerEngine.deliver(connId, 0, PlayoutLane::Speaker, seq, realOpus.data(),
                             static_cast<std::size_t>(realOpusLen));
        workerEngine.deliver(connId, 0, PlayoutLane::Haptic, seq, realOpus.data(),
                             static_cast<std::size_t>(realOpusLen));
        warmExpected += 2U;
        while (workerGw.queuedCalls() < warmExpected &&
               std::chrono::steady_clock::now() < warmDeadline) {
            std::this_thread::yield();
        }
    }
    REQUIRE(workerGw.queuedCalls() == 12U);

    const std::uint64_t workerCallsBefore = workerGw.queuedCalls();
    std::uint64_t workerAllocs = 0U;
    {
        const ProcessZeroAllocScope guard;
        std::uint64_t expectedCalls = workerCallsBefore;
        const auto runDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (std::uint16_t seq = 7U; seq <= 56U; ++seq) {
            workerEngine.deliver(connId, 0, PlayoutLane::Speaker, seq, realOpus.data(),
                                 static_cast<std::size_t>(realOpusLen));
            workerEngine.deliver(connId, 0, PlayoutLane::Haptic, seq, realOpus.data(),
                                 static_cast<std::size_t>(realOpusLen));
            expectedCalls += 2U;
            // Pace against kPlayoutPendingFrames (8) so every frame is decoded
            // on worker_ rather than dropped for queue overflow.
            while (workerGw.queuedCalls() < expectedCalls &&
                   std::chrono::steady_clock::now() < runDeadline) {
                std::this_thread::yield();
            }
        }
        workerAllocs = guard.count();
    }
    CHECK(workerAllocs == 0U);
    CHECK(workerGw.queuedCalls() == workerCallsBefore + 100U);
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

TEST_CASE("alloc law 8: SatelliteClient seals and sends with zero steady-state heap allocations "
          "across all threads",
          "[alloc][laws][net]") {
    REQUIRE(sodium_init() >= 0);
    std::uint16_t rxPort = 0U;
    const int rxFd = bindLoopbackUdp(rxPort);
    REQUIRE(rxFd >= 0);

    dish::net::SatelliteClient client;
    REQUIRE(client.openSocket("127.0.0.1", rxPort));

    const std::array<std::uint8_t, 4> token{0x0AU, 0x0BU, 0x0CU, 0x0DU};
    std::array<std::uint8_t, 32> key{};
    key.fill(0x42U);
    client.setConnectionParams(token, key, dish::proto::kProtocolVersion);

    const std::array<std::uint8_t, 40> micOpus{0xF8U, 0x01U, 0x02U};
    std::array<std::uint8_t, 256> rxBuf{};
    // Warm up the seal and the send before arming the guard.
    client.sendReport(0, 0x1000U, 0U, 0U, 100, -100, 0, 0, 0U);
    client.sendMicAudio(0, 1U, micOpus.data(), micOpus.size());
    REQUIRE(::recv(rxFd, rxBuf.data(), rxBuf.size(), 0) > 0);
    REQUIRE(::recv(rxFd, rxBuf.data(), rxBuf.size(), 0) > 0);

    std::uint64_t allocs = 0U;
    std::uint64_t received = 0U;
    {
        const ProcessZeroAllocScope guard;
        for (int i = 0; i < 100; ++i) {
            client.sendReport(0, static_cast<std::uint16_t>(i), 0U, 0U,
                              static_cast<std::int16_t>(i * 10), 0, 0, 0, 0U);
            client.sendMotion(0, 10, 20, 30, 0, 0, 8192, 1000U);
            client.sendMicAudio(0, static_cast<std::uint16_t>(i + 2), micOpus.data(),
                                micOpus.size());
            while (::recv(rxFd, rxBuf.data(), rxBuf.size(), MSG_DONTWAIT) > 0) { ++received; }
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (received < 200U && std::chrono::steady_clock::now() < deadline) {
            if (::recv(rxFd, rxBuf.data(), rxBuf.size(), 0) > 0) { ++received; }
        }
        allocs = guard.count();
    }

    client.closeSocket();
    ::close(rxFd);
    CHECK(allocs == 0U);
    CHECK(received >= 200U);
}

TEST_CASE("alloc law 9: Moonlight MediaStreamCipher (CBC & GCM), VideoReassembler (Vandermonde RS "
          "FEC + direct slot), and AudioReassembler perform zero steady-state heap allocations",
          "[alloc][laws][moonlight]") {
    using namespace dish::moonrtp;
    const std::array<std::uint8_t, 16> key{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    constexpr std::uint32_t kRikeyId = 0x55AA1122U;

    MediaStreamCipher cipher;
    cipher.setKey(key, kRikeyId);

    // Pre-encrypt 1 CBC audio block and 1 GCM video packet outside the guard.
    std::array<std::uint8_t, 32> plainAudio{};
    plainAudio.fill(0x33U);
    std::array<std::uint8_t, 64> cbcCt{};
    int cbcLen1 = 0;
    int cbcLen2 = 0;
    {
        EVP_CIPHER_CTX* enc = EVP_CIPHER_CTX_new();
        REQUIRE(enc != nullptr);
        std::array<std::uint8_t, 16> iv{};
        dish::bits::storeBe32(iv.data(), kRikeyId + 1U);
        REQUIRE(EVP_EncryptInit_ex(enc, EVP_aes_128_cbc(), nullptr, key.data(), iv.data()) == 1);
        REQUIRE(EVP_EncryptUpdate(enc, cbcCt.data(), &cbcLen1, plainAudio.data(),
                                  static_cast<int>(plainAudio.size())) == 1);
        REQUIRE(EVP_EncryptFinal_ex(enc, cbcCt.data() + cbcLen1, &cbcLen2) == 1);
        EVP_CIPHER_CTX_free(enc);
    }

    std::array<std::uint8_t, 48> plainVideo{};
    plainVideo.fill(0x5AU);
    std::array<std::uint8_t, 96> gcmCt{};
    int gcmLen1 = 0;
    int gcmLen2 = 0;
    {
        EVP_CIPHER_CTX* enc = EVP_CIPHER_CTX_new();
        REQUIRE(enc != nullptr);
        std::array<std::uint8_t, 12> iv{};
        dish::bits::storeLe32(iv.data() + 0, 1U);
        dish::bits::storeLe32(iv.data() + 4, kRikeyId);
        iv[10] = 'V';
        REQUIRE(EVP_EncryptInit_ex(enc, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1);
        REQUIRE(EVP_CIPHER_CTX_ctrl(enc, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1);
        REQUIRE(EVP_EncryptInit_ex(enc, nullptr, nullptr, key.data(), iv.data()) == 1);
        REQUIRE(EVP_EncryptUpdate(enc, gcmCt.data(), &gcmLen1, plainVideo.data(),
                                  static_cast<int>(plainVideo.size())) == 1);
        REQUIRE(EVP_EncryptFinal_ex(enc, gcmCt.data() + gcmLen1, &gcmLen2) == 1);
        REQUIRE(EVP_CIPHER_CTX_ctrl(enc, EVP_CTRL_GCM_GET_TAG, 16,
                                    gcmCt.data() + gcmLen1 + gcmLen2) == 1);
        EVP_CIPHER_CTX_free(enc);
    }

    // Prepare 4 data + 2 Vandermonde parity video packets and 4 data + 1 parity audio packets.
    constexpr std::size_t kShardLen = 64U;
    std::array<std::uint8_t, 4U * kShardLen> vData{};
    vData.fill(0x77U);
    std::array<std::uint8_t, kShardLen> vPar0{};
    REQUIRE(
        encodeVandermondeParityShard(4U, 6U, 0U, vData.data(), kShardLen, kShardLen, vPar0.data()));
    std::array<std::array<std::uint8_t, 32U + kShardLen>, 5> vPkts{};
    auto fillVPkt = [&](std::size_t slot, std::uint32_t frameIdx, std::uint16_t shardIdx,
                        const std::uint8_t* body) {
        auto& pkt = vPkts[slot];
        pkt.fill(0U);
        pkt[0] = 0x80U;
        pkt[1] = 0x60U;
        pkt[3] = static_cast<std::uint8_t>(shardIdx);
        pkt[20] = static_cast<std::uint8_t>(frameIdx & 0xFFU);
        pkt[21] = static_cast<std::uint8_t>((frameIdx >> 8U) & 0xFFU);
        pkt[24] = kNvFlagContainsPicData;
        const std::uint32_t fecInfo =
            (static_cast<std::uint32_t>(shardIdx) << 12U) | (4U << 22U) | (50U << 4U);
        pkt[28] = static_cast<std::uint8_t>(fecInfo & 0xFFU);
        pkt[29] = static_cast<std::uint8_t>((fecInfo >> 8U) & 0xFFU);
        pkt[30] = static_cast<std::uint8_t>((fecInfo >> 16U) & 0xFFU);
        pkt[31] = static_cast<std::uint8_t>((fecInfo >> 24U) & 0xFFU);
        std::memcpy(pkt.data() + 32U, body, kShardLen);
    };
    fillVPkt(0, 1U, 0U, vData.data());
    fillVPkt(1, 1U, 2U, vData.data() + (2U * kShardLen));
    fillVPkt(2, 1U, 3U, vData.data() + (3U * kShardLen));
    fillVPkt(3, 1U, 4U, vPar0.data());

    std::array<std::uint8_t, 4U * 24U> aData{};
    aData.fill(0x22U);
    std::array<std::uint8_t, 24U> aPar0{};
    REQUIRE(encodeVandermondeParityShard(4U, 6U, 0U, aData.data(), 24U, 24U, aPar0.data()));

    VideoReassembler videoRx(4096U);
    AudioReassembler audioRx;
    std::array<std::uint8_t, 4096U> directDst{};
    std::uint64_t framesOut = 0U;
    std::uint64_t opusOut = 0U;

    struct RxCtx {
        std::uint8_t* dst;
        std::size_t cap;
        std::uint64_t* frames;
        std::uint64_t* opus;
    } rctx{directDst.data(), directDst.size(), &framesOut, &opusOut};

    VideoReassembler::Callbacks vcbs{};
    vcbs.ctx = &rctx;
    vcbs.acquireDst = [](void* raw, std::size_t req,
                         std::size_t& outCap) noexcept -> std::uint8_t* {
        auto* c = static_cast<RxCtx*>(raw);
        outCap = c->cap;
        return req <= outCap ? c->dst : nullptr;
    };
    vcbs.onFrame = [](void* raw, const VideoReassembler::FrameReady&) noexcept {
        ++(*static_cast<RxCtx*>(raw)->frames);
    };

    AudioReassembler::Callbacks acbs{};
    acbs.ctx = &rctx;
    acbs.onOpus = [](void* raw, std::uint16_t, const std::uint8_t*, std::size_t) noexcept {
        ++(*static_cast<RxCtx*>(raw)->opus);
    };

    std::array<std::uint8_t, 96> decOut{};
    // Warmup one frame so Vandermonde table is cached and OpenSSL contexts are primed.
    for (std::size_t s = 0U; s < 4U; ++s) {
        videoRx.pushDatagram(vPkts[s].data(), vPkts[s].size(), vcbs);
    }
    REQUIRE(framesOut == 1U);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (std::uint32_t iter = 2U; iter <= 50U; ++iter) {
            const auto cbcDec = cipher.decryptAudioCbc(1U, cbcCt.data(),
                                                       static_cast<std::size_t>(cbcLen1 + cbcLen2),
                                                       decOut.data(), decOut.size());
            const auto gcmDec = cipher.decryptVideoGcm(
                1U, gcmCt.data(), static_cast<std::size_t>(gcmLen1 + gcmLen2 + 16), decOut.data(),
                decOut.size());
            (void)cbcDec;
            (void)gcmDec;

            fillVPkt(0, iter, 0U, vData.data());
            fillVPkt(1, iter, 2U, vData.data() + (2U * kShardLen));
            fillVPkt(2, iter, 3U, vData.data() + (3U * kShardLen));
            fillVPkt(3, iter, 4U, vPar0.data());
            for (std::size_t s = 0U; s < 4U; ++s) {
                videoRx.pushDatagram(vPkts[s].data(), vPkts[s].size(), vcbs);
            }

            const auto baseSeq = static_cast<std::uint16_t>((iter - 2U) * 4U);
            std::array<std::uint8_t, kRtpHeaderBytes + 24U> aPkt{};
            aPkt[0] = 0x80U;
            aPkt[1] = kAudioRtpPayloadOpus;
            std::memcpy(aPkt.data() + kRtpHeaderBytes, aData.data(), 24U);
            for (const std::uint16_t off :
                 {std::uint16_t{1U}, std::uint16_t{0U}, std::uint16_t{3U}}) {
                const auto seq = static_cast<std::uint16_t>(baseSeq + off);
                aPkt[2] = static_cast<std::uint8_t>((seq >> 8U) & 0xFFU);
                aPkt[3] = static_cast<std::uint8_t>(seq & 0xFFU);
                audioRx.pushDatagram(aPkt.data(), aPkt.size(), acbs);
            }
            std::array<std::uint8_t, kRtpHeaderBytes + 12U + 24U> fPkt{};
            fPkt[0] = 0x80U;
            fPkt[1] = kAudioRtpPayloadFec;
            fPkt[kRtpHeaderBytes + 2] = static_cast<std::uint8_t>((baseSeq >> 8U) & 0xFFU);
            fPkt[kRtpHeaderBytes + 3] = static_cast<std::uint8_t>(baseSeq & 0xFFU);
            std::memcpy(fPkt.data() + kRtpHeaderBytes + 12U, aPar0.data(), 24U);
            audioRx.pushDatagram(fPkt.data(), fPkt.size(), acbs);
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(framesOut == 50U);
    CHECK(opusOut >= 190U);
}

TEST_CASE("alloc law 10: PlaybackBuffer (2.0/5.1/7.1 drift resampling), CursorMailbox, and "
          "GamepadNavBridge hot path perform zero steady-state heap allocations",
          "[alloc][laws][audio][input]") {
    using namespace dish::screen;
    std::array<std::int16_t, kSoundPacketFrames * 8U> pcmIn{};
    pcmIn.fill(1500);
    std::array<std::int16_t, kSoundPacketFrames * 8U> pcmOut{};

    PlaybackBuffer buf2(2U);
    PlaybackBuffer buf6(6U);
    PlaybackBuffer buf8(8U);
    for (int i = 0; i < 6; ++i) {
        buf2.add(pcmIn.data(), kSoundPacketFrames);
        buf6.add(pcmIn.data(), kSoundPacketFrames);
        buf8.add(pcmIn.data(), kSoundPacketFrames);
    }

    CursorMailbox cursorBox;
    CursorShapeSnapshot cursorSnap{};
    std::array<std::uint8_t, 64> rgba4x4{};
    rgba4x4.fill(0xFFU);

    dish::source::nav::GamepadNavBridge nav;
    nav.setPlaySurfaceActive(true);
    nav.setPlayOverlayOpen(false);
    nav.setDesktopInputMode(true);

    std::uint64_t allocs = 0U;
    {
        const ZeroAllocScope guard;
        for (int i = 0; i < 120; ++i) {
            buf2.add(pcmIn.data(), kSoundPacketFrames);
            buf2.play(pcmOut.data(), kSoundPacketFrames);
            buf6.add(pcmIn.data(), kSoundPacketFrames);
            buf6.play(pcmOut.data(), kSoundPacketFrames);
            buf8.add(pcmIn.data(), kSoundPacketFrames);
            buf8.play(pcmOut.data(), kSoundPacketFrames);

            cursorBox.publishStandard(true, static_cast<std::int16_t>(i),
                                      static_cast<std::int16_t>(i), static_cast<std::uint16_t>(i),
                                      kCursorStandardHand);
            cursorBox.publishCustomRgba(true, 10, 20, static_cast<std::uint16_t>(i + 1), 4U, 4U, 0U,
                                        0U, rgba4x4.data(), rgba4x4.size());
            (void)cursorBox.read(cursorSnap);

            (void)nav.processGamepadState(0U, 28000, -12000, 0U, 1000 + (i * 8), 0, 22000, 0U, 0U);
            // Multi-pad interleaved SdlInput hot-path (fixed std::array<PadNavState, 16>):
            // zero allocations even when 4 controllers send states simultaneously.
            for (std::uint32_t pad = 0U; pad < 4U; ++pad) {
                (void)nav.processGamepadStateForPad(pad, (i % 4 == 0) ? 0x1000U : 0U, 18000, -9000,
                                                    0U, 1000 + (i * 8), 0, 14000, 0U, 0U);
            }
        }
        allocs = guard.count();
    }
    CHECK(allocs == 0U);
    CHECK(cursorSnap.active);
}

TEST_CASE("alloc law 11: MoonlightControlStream direct sends perform zero heap allocations and "
          "zero ENet slab fallbacks across all threads",
          "[alloc][laws][moonlight]") {
    constexpr std::array<std::uint8_t, 16> kKey = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                                                   0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01};
    dish::test::MoonlightLoopbackPeer peer(kKey);
    REQUIRE(peer.listening());

    dish::source::moon::MoonlightControlStream stream;
    REQUIRE(stream.start("127.0.0.1", peer.port(), 0U, kKey));
    const auto connectDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((!stream.isConnected() || !peer.connected()) &&
           std::chrono::steady_clock::now() < connectDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(stream.isConnected());
    REQUIRE(peer.connected());

    // Warm up one direct send + ACK cycle outside the allocation guard.
    stream.sendControllerMulti(0, 1, 0, 0, 0, 0, 0, 100, 0);
    const auto warmDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (peer.receivedInput() < 1U && std::chrono::steady_clock::now() < warmDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(peer.receivedInput() >= 1U);
    peer.resetCounters();

    const std::uint64_t fallbackBefore = dish::source::moon::enetSlabFallbackAllocations();
    std::uint64_t allocs = 0U;
    constexpr std::uint64_t kRounds = 80U;
    constexpr std::uint64_t kExpected = kRounds * 3U;
    {
        const ProcessZeroAllocScope guard;
        for (std::uint64_t i = 0U; i < kRounds; ++i) {
            stream.sendControllerMulti(0, 1, 0x1000U, 0, 0, static_cast<std::int16_t>(i * 10U), 0,
                                       static_cast<std::int16_t>(i), 0);
            stream.sendControllerMotion(0, dish::moonproto::kMotionGyroscope, 0.1F, -0.2F, 0.3F);
            stream.sendControllerTouch(0, dish::moonproto::kTouchEventMove, 1U, 0.5F, 0.5F, 1.0F);
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
        const auto rxDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (peer.receivedInput() < kExpected && std::chrono::steady_clock::now() < rxDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        allocs = guard.count();
    }
    const std::uint64_t fallbackAfter = dish::source::moon::enetSlabFallbackAllocations();

    stream.stop(false);
    peer.stop();

    CHECK(allocs == 0U);
    CHECK(fallbackAfter == fallbackBefore);
    CHECK(peer.receivedInput() == kExpected);
    CHECK(peer.rejected() == 0U);
}
