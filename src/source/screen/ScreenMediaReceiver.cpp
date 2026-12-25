// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMediaReceiver.h"

#include "core/thread/TrackedMutex.h"

#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <limits>

namespace dish::source::screen {

ScreenMediaReceiver::ScreenMediaReceiver(
    int sock, const sockaddr_in& peer, const dish::screen::StreamOffer& offer,
    const dish::screen::StreamKeys& keys, const dish::screen::StreamClock& clock,
    dish::screen::DecoderLink& decoder, dish::screen::SoundLink& sound,
    dish::screen::ViewerCounters& counters, const Wakes& wakes, PriorityRequester* priority)
    : sock_(sock), peer_(peer), clock_(clock), wakes_(wakes), priority_(priority),
      lane_(offer, keys, decoder, sound, counters, lanePort()), wakeFd_(openWakeFd()) {}

ScreenMediaReceiver::~ScreenMediaReceiver() {
    stop();
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

dish::screen::LanePort ScreenMediaReceiver::lanePort() noexcept {
    dish::screen::LanePort port;
    port.context = this;
    port.send = [](void* self, const std::uint8_t* datagram, std::size_t len) {
        const auto* receiver = static_cast<const ScreenMediaReceiver*>(self);
        const ssize_t sent =
            ::sendto(receiver->sock_, datagram, len, MSG_DONTWAIT,
                     reinterpret_cast<const sockaddr*>(&receiver->peer_), sizeof(receiver->peer_));
        static_cast<void>(sent);
    };
    port.frameReady = [](void* self) {
        const Wakes& wakes = static_cast<const ScreenMediaReceiver*>(self)->wakes_;
        if (wakes.frameReady != nullptr) { wakes.frameReady(wakes.context); }
    };
    port.soundReady = [](void* self) {
        const Wakes& wakes = static_cast<const ScreenMediaReceiver*>(self)->wakes_;
        if (wakes.soundReady != nullptr) { wakes.soundReady(wakes.context); }
    };
    return port;
}

bool ScreenMediaReceiver::start() {
    if (sock_ < 0 || wakeFd_ < 0 || !lane_.isArmed() || thread_.joinable()) { return false; }
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([this] { run(); });
    return true;
}

void ScreenMediaReceiver::stop() {
    stopping_.store(true, std::memory_order_release);
    if (!thread_.joinable()) { return; }
    wake();
    thread_.join();
}

void ScreenMediaReceiver::run() noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaReceive);
    pthread_setname_np(pthread_self(), "dish-media-rx");
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::MediaReceive); }

    while (!stopping_.load(std::memory_order_acquire)) {
        lane_.settle(clock_.nowUs());
        const std::uint64_t deadline = lane_.deadlineUs();
        const std::uint64_t now = clock_.nowUs();
        const std::uint64_t waitUs = deadline == std::numeric_limits<std::uint64_t>::max()
                                         ? std::numeric_limits<std::uint64_t>::max()
                                         : (deadline <= now ? 0ULL : (deadline - now));
        waitForMedia(sock_, wakeFd_, waitUs);
        readAll();
    }
}

void ScreenMediaReceiver::readAll() noexcept {
    for (;;) {
        const std::size_t count = batch_.read(sock_);
        const std::uint64_t now = clock_.nowUs();
        for (std::size_t i = 0; i < count; ++i) {
            lane_.onDatagram(batch_.bytes(i), batch_.length(i), now);
        }
        if (count < DatagramBatch::kMessages || stopping_.load(std::memory_order_relaxed)) {
            return;
        }
        lane_.settle(now);
    }
}

} // namespace dish::source::screen
