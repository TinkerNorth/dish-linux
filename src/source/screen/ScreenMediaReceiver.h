// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dedicated MediaReceive thread owning one Protocol 6 LaneReceiver over a raw
// IPv4 UDP socket. Takes ZERO TrackedMutex locks and performs ZERO heap
// allocations while running (enforced by DishLockLawTests Lock Law 8).

#pragma once

#include "core/screen/LaneReceiver.h"
#include "core/screen/StreamClock.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/system/ThreadPriority.h"

#include <netinet/in.h>

#include <atomic>
#include <thread>

namespace dish::source::screen {

class ScreenMediaReceiver {
  public:
    struct Wakes {
        void* context = nullptr;
        void (*frameReady)(void* context) = nullptr;
        void (*soundReady)(void* context) = nullptr;
    };

    ScreenMediaReceiver(int sock, const sockaddr_in& peer, const dish::screen::StreamOffer& offer,
                        const dish::screen::StreamKeys& keys,
                        const dish::screen::StreamClock& clock, dish::screen::DecoderLink& decoder,
                        dish::screen::SoundLink& sound, dish::screen::ViewerCounters& counters,
                        const Wakes& wakes, PriorityRequester* priority = nullptr);
    ~ScreenMediaReceiver();

    ScreenMediaReceiver(const ScreenMediaReceiver&) = delete;
    ScreenMediaReceiver& operator=(const ScreenMediaReceiver&) = delete;

    bool start();
    void stop();

    // Thread-safe non-blocking wake (e.g. decoder requests recovery or report).
    void wake() const noexcept { signalWakeFd(wakeFd_); }
    int wakeFd() const noexcept { return wakeFd_; }

    // Thread-safe fallback channel update for live REST PATCH switches when
    // paired with a legacy Satellite whose AudioHeader bits 2..3 are zero.
    void setAudioChannels(std::uint8_t channels) noexcept { lane_.setAudioChannels(channels); }

  private:
    void run() noexcept;
    void readAll() noexcept;
    dish::screen::LanePort lanePort() noexcept;

    int sock_ = -1;
    sockaddr_in peer_{};
    const dish::screen::StreamClock& clock_;
    Wakes wakes_{};
    PriorityRequester* priority_ = nullptr;
    dish::screen::LaneReceiver lane_;
    int wakeFd_ = -1;
    DatagramBatch batch_;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace dish::source::screen
