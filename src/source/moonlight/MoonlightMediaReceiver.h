// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean-room LGPL-3.0 Moonlight RTP video (UDP 47998) & audio (UDP 48000)
// receiver feeding directly into Dish's zero-lock DecoderLink / ScreenVideoDecoder
// and SoundLink / ScreenAudioOutput pipeline (D-98).
// Runs on ThreadRole::MediaReceive with zero TrackedMutex locks and zero
// steady-state heap allocations.

#pragma once

#include "core/moonlight/MoonlightRtp.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "source/system/ThreadPriority.h"

#include <netinet/in.h>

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
        sockaddr_in videoPeer{};
        sockaddr_in audioPeer{};
        std::string videoPingPayload;
        std::string audioPingPayload;
        std::array<std::uint8_t, 16> rikey{};
        std::uint32_t rikeyId = 0U;
        bool encryptVideo = false;
        bool encryptAudio = false;
        std::uint32_t maxFrameBytes = 2U * 1024U * 1024U;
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

  private:
    static constexpr std::size_t kSlotCount = 4U;

    void loop() noexcept;
    void sendPingsIfDue(std::uint64_t nowUs) noexcept;
    void reclaimReturnedSlots() noexcept;
    void drainVideoSocket(std::uint64_t nowUs) noexcept;
    void drainAudioSocket(std::uint64_t nowUs) noexcept;
    void publishVideoFrame(const moonrtp::VideoReassembler::FrameReady& frame,
                           std::uint64_t nowUs) noexcept;
    void publishAudioPacket(std::uint16_t seq, const std::uint8_t* opus, std::size_t len) noexcept;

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
    std::uint32_t audioPacketCounter_ = 0U;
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
