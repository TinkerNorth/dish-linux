// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightMediaReceiver.h"

#include "core/moonlight/MoonlightWire.h"
#include "core/thread/TrackedMutex.h"
#include "source/screen/ScreenMediaSocket.h"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace dish::source::moon {

namespace {

constexpr std::uint64_t kPingIntervalUs = 500'000ULL;
constexpr std::size_t kRecvBatch = 32U;
constexpr std::size_t kMaxDatagramBytes = 2048U;

} // namespace

MoonlightMediaReceiver::MoonlightMediaReceiver(
    const Config& config, dish::screen::StreamClock& clock, dish::screen::DecoderLink& decoderLink,
    dish::screen::SoundLink& soundLink, dish::screen::ViewerCounters& counters, Callbacks callbacks,
    const PriorityRequester* priority)
    : config_(config), clock_(clock), decoderLink_(decoderLink), soundLink_(soundLink),
      counters_(counters), callbacks_(callbacks), priority_(priority),
      videoReasm_(config.maxFrameBytes), wakeFd_(screen::openWakeFd()) {
    videoReasm_.setVideoEncryption(config_.encryptVideo, config_.rikey, config_.rikeyId);
    audioReasm_.setAudioEncryption(config_.encryptAudio, config_.rikey, config_.rikeyId);
    for (auto& slot : frameSlots_) {
        slot.resize(static_cast<std::size_t>(config_.maxFrameBytes) + 64U, 0U);
    }
}

MoonlightMediaReceiver::~MoonlightMediaReceiver() {
    stop();
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

bool MoonlightMediaReceiver::start() {
    if (thread_.joinable()) { return true; }
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([this] { loop(); });
    return true;
}

void MoonlightMediaReceiver::stop() {
    stopping_.store(true, std::memory_order_release);
    screen::signalWakeFd(wakeFd_);
    if (thread_.joinable()) { thread_.join(); }
}

void MoonlightMediaReceiver::sendPingsIfDue(std::uint64_t nowUs) noexcept {
    if (lastPingUs_ != 0ULL && nowUs >= lastPingUs_ && (nowUs - lastPingUs_) < kPingIntervalUs) {
        return;
    }
    lastPingUs_ = nowUs;
    ++pingSeq_;

    std::array<std::uint8_t, moonwire::kRtpPingSize> buf{};
    if (config_.videoSockFd >= 0 && config_.videoPeer.sin_port != 0U) {
        const std::size_t n = moonwire::encodeRtpPing(buf.data(), config_.videoPingPayload.data(),
                                                      config_.videoPingPayload.size(), pingSeq_);
        (void)::sendto(config_.videoSockFd, buf.data(), n, MSG_DONTWAIT,
                       reinterpret_cast<const sockaddr*>(&config_.videoPeer),
                       sizeof(config_.videoPeer));
    }
    if (config_.audioSockFd >= 0 && config_.audioPeer.sin_port != 0U) {
        const std::size_t n = moonwire::encodeRtpPing(buf.data(), config_.audioPingPayload.data(),
                                                      config_.audioPingPayload.size(), pingSeq_);
        (void)::sendto(config_.audioSockFd, buf.data(), n, MSG_DONTWAIT,
                       reinterpret_cast<const sockaddr*>(&config_.audioPeer),
                       sizeof(config_.audioPeer));
    }
}

void MoonlightMediaReceiver::reclaimReturnedSlots() noexcept {
    std::uint8_t returned = 0U;
    while (decoderLink_.givenBack.pop(&returned, 1U) == 1U) {
        if (returned < kSlotCount) { slotOwnedByDecoder_[returned] = false; }
    }
}

void MoonlightMediaReceiver::publishVideoFrame(const moonrtp::VideoReassembler::FrameReady& frame,
                                               std::uint64_t nowUs) noexcept {
    reclaimReturnedSlots();

    std::uint8_t slotIdx = static_cast<std::uint8_t>(kSlotCount);
    for (std::uint8_t i = 0U; i < kSlotCount; ++i) {
        if (!slotOwnedByDecoder_[i]) {
            slotIdx = i;
            break;
        }
    }
    if (slotIdx >= kSlotCount || frame.size > config_.maxFrameBytes) {
        counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
        return;
    }

    std::memcpy(frameSlots_[slotIdx].data(), frame.data, frame.size);
    slotOwnedByDecoder_[slotIdx] = true;

    dish::screen::ReadyFrame ready;
    ready.bytes = frameSlots_[slotIdx].data();
    ready.len = static_cast<std::uint32_t>(frame.size);
    ready.slot = slotIdx;
    ready.frame = frame.frameIndex;
    ready.life = decoderLink_.life.load(std::memory_order_acquire);
    ready.keyframe = frame.keyframe;
    ready.hdr10 = counters_.hdr10Active.load(std::memory_order_relaxed);
    (void)nowUs;

    if (decoderLink_.ready.push(&ready, 1U) == 1U) {
        counters_.framesShown.fetch_add(1ULL, std::memory_order_relaxed);
        ++windowFrames_;
        if (callbacks_.frameReady != nullptr) { callbacks_.frameReady(callbacks_.context); }
    } else {
        slotOwnedByDecoder_[slotIdx] = false;
        counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
    }

    if (callbacks_.sendFecStatus != nullptr) {
        callbacks_.sendFecStatus(callbacks_.context, frame.fec);
    }
}

void MoonlightMediaReceiver::publishAudioPacket(std::uint16_t /*seq*/, const std::uint8_t* opus,
                                                std::size_t len) noexcept {
    if (opus == nullptr || len == 0U || len > dish::screen::kMaxSoundPacketBytes) { return; }
    dish::screen::SoundPacket pkt{};
    pkt.seq = ++audioPacketCounter_;
    pkt.primaryBytes = static_cast<std::uint16_t>(len);
    pkt.previousBytes = 0U;
    pkt.pcm16 = false;
    std::memcpy(pkt.bytes.data(), opus, len);
    if (soundLink_.packets.push(&pkt, 1U) == 1U) {
        if (callbacks_.soundReady != nullptr) { callbacks_.soundReady(callbacks_.context); }
    }
}

void MoonlightMediaReceiver::drainVideoSocket(std::uint64_t nowUs) noexcept {
    if (config_.videoSockFd < 0) { return; }
    static thread_local std::array<std::array<std::uint8_t, kMaxDatagramBytes>, kRecvBatch> bufs{};
    static thread_local std::array<iovec, kRecvBatch> iovs{};
    static thread_local std::array<mmsghdr, kRecvBatch> msgs{};
    for (std::size_t i = 0; i < kRecvBatch; ++i) {
        iovs[i].iov_base = bufs[i].data();
        iovs[i].iov_len = kMaxDatagramBytes;
        msgs[i] = mmsghdr{};
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }

    for (;;) {
        const int got = ::recvmmsg(config_.videoSockFd, msgs.data(),
                                   static_cast<unsigned int>(kRecvBatch), MSG_DONTWAIT, nullptr);
        if (got <= 0) { break; }
        counters_.heardUs.store(nowUs, std::memory_order_relaxed);
        for (int i = 0; i < got; ++i) {
            const auto n = static_cast<std::size_t>(msgs[static_cast<std::size_t>(i)].msg_len);
            windowBytes_ += n;
            videoReasm_.pushDatagram(
                bufs[static_cast<std::size_t>(i)].data(), n,
                [this, nowUs](const moonrtp::VideoReassembler::FrameReady& frame) {
                    publishVideoFrame(frame, nowUs);
                },
                [this](std::uint32_t lostFrame) {
                    counters_.framesLost.fetch_add(1ULL, std::memory_order_relaxed);
                    if (callbacks_.invalidateRefFrames != nullptr) {
                        callbacks_.invalidateRefFrames(callbacks_.context, lostFrame);
                    }
                    if (callbacks_.requestIdr != nullptr) {
                        callbacks_.requestIdr(callbacks_.context);
                    }
                });
        }
        if (got < static_cast<int>(kRecvBatch)) { break; }
    }
}

void MoonlightMediaReceiver::drainAudioSocket(std::uint64_t nowUs) noexcept {
    if (config_.audioSockFd < 0) { return; }
    std::array<std::uint8_t, 1024U> buf{};
    for (;;) {
        const ssize_t n = ::recv(config_.audioSockFd, buf.data(), buf.size(), MSG_DONTWAIT);
        if (n <= 0) { break; }
        counters_.heardUs.store(nowUs, std::memory_order_relaxed);
        windowBytes_ += static_cast<std::size_t>(n);
        audioReasm_.pushDatagram(buf.data(), static_cast<std::size_t>(n),
                                 [this](std::uint16_t seq, const std::uint8_t* opus,
                                        std::size_t len) { publishAudioPacket(seq, opus, len); });
    }
}

void MoonlightMediaReceiver::loop() noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaReceive);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::MediaReceive); }

    lastRateWindowUs_ = clock_.nowUs();
    sendPingsIfDue(lastRateWindowUs_);

    while (!stopping_.load(std::memory_order_acquire)) {
        pollfd fds[3]{};
        nfds_t nfds = 0;
        if (config_.videoSockFd >= 0) {
            fds[nfds].fd = config_.videoSockFd;
            fds[nfds].events = POLLIN;
            ++nfds;
        }
        if (config_.audioSockFd >= 0) {
            fds[nfds].fd = config_.audioSockFd;
            fds[nfds].events = POLLIN;
            ++nfds;
        }
        if (wakeFd_ >= 0) {
            fds[nfds].fd = wakeFd_;
            fds[nfds].events = POLLIN;
            ++nfds;
        }

        (void)::poll(fds, nfds, 10);
        const std::uint64_t nowUs = clock_.nowUs();
        if (wakeFd_ >= 0) { screen::drainWakeFd(wakeFd_); }

        reclaimReturnedSlots();
        drainVideoSocket(nowUs);
        drainAudioSocket(nowUs);
        sendPingsIfDue(nowUs);

        if (nowUs >= lastRateWindowUs_ && (nowUs - lastRateWindowUs_) >= 1'000'000ULL) {
            const std::uint64_t elapsedUs = nowUs - lastRateWindowUs_;
            counters_.bitsPerSecond.store((windowBytes_ * 8ULL * 1'000'000ULL) / elapsedUs,
                                          std::memory_order_relaxed);
            counters_.shownPerSecond.store((windowFrames_ * 1'000'000ULL) / elapsedUs,
                                           std::memory_order_relaxed);
            windowBytes_ = 0ULL;
            windowFrames_ = 0ULL;
            lastRateWindowUs_ = nowUs;
        }
    }
}

} // namespace dish::source::moon
