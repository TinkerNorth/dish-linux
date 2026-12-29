// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room LGPL-3.0 Moonlight RTP video (UDP 47998) & audio (UDP 48000)
// receiver feeding directly into Dish's zero-lock DecoderLink / ScreenVideoDecoder
// and SoundLink / ScreenAudioOutput pipeline (D-98).
// Runs on ThreadRole::MediaReceive with zero TrackedMutex locks, zero
// steady-state heap allocations, direct slot assembly, and pre-initialized
// recvmmsg batches for both video and audio.

#pragma once

#include "core/moonlight/MoonlightRtp.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/system/ThreadPriority.h"

#include <sys/socket.h>
#include <sys/uio.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace dish::source::moon {

class MoonlightMediaReceiver {
  public:
    struct Config {
        int videoSockFd = -1; // Non-owning UDP socket bound for video RTP
        int audioSockFd = -1; // Non-owning UDP socket bound for audio RTP
        screen::MediaPeer videoPeer{};
        screen::MediaPeer audioPeer{};
        std::string videoPingPayload;
        std::string audioPingPayload;
        std::array<std::uint8_t, 16> rikey{};
        std::uint32_t rikeyId = 0U;
        bool encryptVideo = false;
        bool encryptAudio = false;
        std::uint32_t maxFrameBytes = 2U * 1024U * 1024U;
        // Optional session-owned atomic HDR10 flag updated by MoonlightRx
        // without ever touching MediaPipeline.
        const std::atomic<bool>* hdr10Flag = nullptr;
    };

    struct Callbacks {
        void* context = nullptr;
        void (*frameReady)(void* ctx) = nullptr;
        void (*soundReady)(void* ctx) = nullptr;
        void (*sendFecStatus)(void* ctx, const moonrtp::VideoFrameFecReport& report) = nullptr;
        void (*requestIdr)(void* ctx) = nullptr;
        void (*invalidateRefFrames)(void* ctx, std::uint32_t lostFrame) = nullptr;
    };

    MoonlightMediaReceiver(const Config& config, dish::screen::StreamClock& clock,
                           dish::screen::DecoderLink& decoderLink,
                           dish::screen::SoundLink& soundLink,
                           dish::screen::ViewerCounters& counters, Callbacks callbacks,
                           const PriorityRequester* priority = nullptr);
    ~MoonlightMediaReceiver();

    MoonlightMediaReceiver(const MoonlightMediaReceiver&) = delete;
    MoonlightMediaReceiver& operator=(const MoonlightMediaReceiver&) = delete;

    bool start();
    void stop();

    // DESK-EDGE-20: drains DecoderLink::decoded and copies decode10us/behind
    // into ViewerCounters (exposed for deterministic unit tests as well as loop()).
    void drainDecodedTelemetry() noexcept;

  private:
    static constexpr std::size_t kSlotCount = 4U;
    static constexpr std::size_t kVideoRecvBatch = 32U;
    static constexpr std::size_t kAudioRecvBatch = 16U;
    static constexpr std::size_t kMaxVideoDatagramBytes = 2048U;
    static constexpr std::size_t kMaxAudioDatagramBytes = 1024U;

    void loop() noexcept;
    void sendPingsIfDue(std::uint64_t nowUs) noexcept;
    void reclaimReturnedSlots() noexcept;
    void drainVideoSocket(std::uint64_t nowUs) noexcept;
    void drainAudioSocket(std::uint64_t nowUs) noexcept;
    std::uint8_t* acquireVideoSlotBuffer(std::size_t requiredBytes, std::size_t& outCap) noexcept;
    void publishVideoFrame(const moonrtp::VideoReassembler::FrameReady& frame) noexcept;
    void handleVideoGap(std::uint32_t lostFrame) noexcept;
    void publishAudioPacket(std::uint16_t rtpSeq, const std::uint8_t* opus,
                            std::size_t len) noexcept;

    static std::uint8_t* acquireDstThunk(void* ctx, std::size_t requiredBytes,
                                         std::size_t& outCap) noexcept;
    static void onFrameThunk(void* ctx,
                             const moonrtp::VideoReassembler::FrameReady& frame) noexcept;
    static void onGapThunk(void* ctx, std::uint32_t lostFrame) noexcept;
    static void onOpusThunk(void* ctx, std::uint16_t rtpSeq, const std::uint8_t* opus,
                            std::size_t len) noexcept;

    Config config_;
    dish::screen::StreamClock& clock_;
    dish::screen::DecoderLink& decoderLink_;
    dish::screen::SoundLink& soundLink_;
    dish::screen::ViewerCounters& counters_;
    Callbacks callbacks_;
    const PriorityRequester* priority_ = nullptr;

    moonrtp::VideoReassembler videoReasm_;
    moonrtp::AudioReassembler audioReasm_;
    std::array<std::vector<std::uint8_t>, kSlotCount> frameSlots_{};
    std::array<bool, kSlotCount> slotOwnedByDecoder_{};
    std::uint8_t pendingPublishSlot_ = static_cast<std::uint8_t>(kSlotCount);

    // Pre-initialized recvmmsg batch storage (zero per-drain re-init, zero alloc).
    std::array<std::array<std::uint8_t, kMaxVideoDatagramBytes>, kVideoRecvBatch> videoBufs_{};
    std::array<iovec, kVideoRecvBatch> videoIovs_{};
    std::array<mmsghdr, kVideoRecvBatch> videoMsgs_{};

    std::array<std::array<std::uint8_t, kMaxAudioDatagramBytes>, kAudioRecvBatch> audioBufs_{};
    std::array<iovec, kAudioRecvBatch> audioIovs_{};
    std::array<mmsghdr, kAudioRecvBatch> audioMsgs_{};

    // Monotonically extended 32-bit audio RTP sequence (preserves gaps for Opus PLC).
    bool hasAudioSeq_ = false;
    std::uint16_t lastAudioRtpSeq_ = 0U;
    std::uint32_t extendedAudioSeq_ = 0U;

    std::uint32_t pingSeq_ = 0U;
    std::uint64_t lastPingUs_ = 0ULL;
    std::uint64_t lastRateWindowUs_ = 0ULL;
    std::uint64_t windowBytes_ = 0ULL;
    std::uint64_t windowFrames_ = 0ULL;

    int wakeFd_ = -1;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace dish::source::moon
