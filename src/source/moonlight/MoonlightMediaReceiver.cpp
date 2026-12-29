// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightMediaReceiver.h"

#include "core/moonlight/MoonlightWire.h"
#include "architecture/TrackedMutex.h"
#include "source/screen/ScreenMediaSocket.h"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace dish::source::moon {

namespace {

constexpr std::uint64_t kPingIntervalUs = 500'000ULL;
constexpr std::uint64_t kRateWindowUs = 1'000'000ULL;
constexpr int kMaxPollTimeoutMs = 250;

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

    // Pre-initialize recvmmsg iov/mmsghdr descriptors once at construction.
    for (std::size_t i = 0U; i < kVideoRecvBatch; ++i) {
        videoIovs_[i].iov_base = videoBufs_[i].data();
        videoIovs_[i].iov_len = kMaxVideoDatagramBytes;
        videoMsgs_[i] = mmsghdr{};
        videoMsgs_[i].msg_hdr.msg_iov = &videoIovs_[i];
        videoMsgs_[i].msg_hdr.msg_iovlen = 1;
    }
    for (std::size_t i = 0U; i < kAudioRecvBatch; ++i) {
        audioIovs_[i].iov_base = audioBufs_[i].data();
        audioIovs_[i].iov_len = kMaxAudioDatagramBytes;
        audioMsgs_[i] = mmsghdr{};
        audioMsgs_[i].msg_hdr.msg_iov = &audioIovs_[i];
        audioMsgs_[i].msg_hdr.msg_iovlen = 1;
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
    if (config_.videoSockFd >= 0 && config_.videoPeer.valid()) {
        const std::size_t n = moonwire::encodeRtpPing(buf.data(), config_.videoPingPayload.data(),
                                                      config_.videoPingPayload.size(), pingSeq_);
        (void)::sendto(config_.videoSockFd, buf.data(), n, MSG_DONTWAIT | MSG_NOSIGNAL,
                       reinterpret_cast<const sockaddr*>(&config_.videoPeer.addr),
                       config_.videoPeer.len);
    }
    if (config_.audioSockFd >= 0 && config_.audioPeer.valid()) {
        const std::size_t n = moonwire::encodeRtpPing(buf.data(), config_.audioPingPayload.data(),
                                                      config_.audioPingPayload.size(), pingSeq_);
        (void)::sendto(config_.audioSockFd, buf.data(), n, MSG_DONTWAIT | MSG_NOSIGNAL,
                       reinterpret_cast<const sockaddr*>(&config_.audioPeer.addr),
                       config_.audioPeer.len);
    }
}

void MoonlightMediaReceiver::reclaimReturnedSlots() noexcept {
    std::uint8_t returned = 0U;
    while (decoderLink_.givenBack.pop(&returned, 1U) == 1U) {
        if (returned < kSlotCount) { slotOwnedByDecoder_[returned] = false; }
    }
    drainDecodedTelemetry();
}

void MoonlightMediaReceiver::drainDecodedTelemetry() noexcept {
    dish::screen::DecodedFrame decoded;
    while (decoderLink_.decoded.tryPop(decoded)) {
        if (decoded.shown) {
            counters_.framesShown.fetch_add(1ULL, std::memory_order_relaxed);
            ++windowFrames_;
        } else {
            counters_.framesDropped.fetch_add(1ULL, std::memory_order_relaxed);
        }
    }
    counters_.decode10us.store(decoderLink_.decode10us.load(std::memory_order_acquire),
                               std::memory_order_relaxed);
    counters_.behind.store(decoderLink_.behind.load(std::memory_order_acquire),
                           std::memory_order_relaxed);
}

std::uint8_t* MoonlightMediaReceiver::acquireVideoSlotBuffer(std::size_t requiredBytes,
                                                             std::size_t& outCap) noexcept {
    reclaimReturnedSlots();
    pendingPublishSlot_ = static_cast<std::uint8_t>(kSlotCount);
    outCap = 0U;
    if (requiredBytes > config_.maxFrameBytes) {
        counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
        return nullptr;
    }
    for (std::uint8_t i = 0U; i < kSlotCount; ++i) {
        if (!slotOwnedByDecoder_[i]) {
            pendingPublishSlot_ = i;
            outCap = config_.maxFrameBytes;
            return frameSlots_[i].data();
        }
    }
    counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
    return nullptr;
}

void MoonlightMediaReceiver::publishVideoFrame(
    const moonrtp::VideoReassembler::FrameReady& frame) noexcept {
    const std::uint8_t slotIdx = pendingPublishSlot_;
    pendingPublishSlot_ = static_cast<std::uint8_t>(kSlotCount);
    if (slotIdx >= kSlotCount || frame.size > config_.maxFrameBytes) {
        counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
        return;
    }

    slotOwnedByDecoder_[slotIdx] = true;

    const bool hdr10Now = config_.hdr10Flag != nullptr
                              ? config_.hdr10Flag->load(std::memory_order_relaxed)
                              : counters_.hdr10Active.load(std::memory_order_relaxed);
    counters_.hdr10Active.store(hdr10Now, std::memory_order_relaxed);

    dish::screen::ReadyFrame ready;
    ready.bytes = frameSlots_[slotIdx].data();
    ready.len = static_cast<std::uint32_t>(frame.size);
    ready.slot = slotIdx;
    ready.frame = frame.frameIndex;
    ready.life = decoderLink_.life.load(std::memory_order_acquire);
    ready.keyframe = frame.keyframe;
    ready.hdr10 = hdr10Now;

    if (decoderLink_.ready.push(&ready, 1U) == 1U) {
        if (callbacks_.frameReady != nullptr) { callbacks_.frameReady(callbacks_.context); }
    } else {
        slotOwnedByDecoder_[slotIdx] = false;
        counters_.framesDropped.fetch_add(1U, std::memory_order_relaxed);
    }

    if (callbacks_.sendFecStatus != nullptr) {
        callbacks_.sendFecStatus(callbacks_.context, frame.fec);
    }
}

void MoonlightMediaReceiver::handleVideoGap(std::uint32_t lostFrame) noexcept {
    counters_.framesLost.fetch_add(1ULL, std::memory_order_relaxed);
    if (callbacks_.invalidateRefFrames != nullptr) {
        callbacks_.invalidateRefFrames(callbacks_.context, lostFrame);
    }
    if (callbacks_.requestIdr != nullptr) { callbacks_.requestIdr(callbacks_.context); }
}

void MoonlightMediaReceiver::publishAudioPacket(std::uint16_t rtpSeq, const std::uint8_t* opus,
                                                std::size_t len) noexcept {
    if (opus == nullptr || len == 0U || len > dish::screen::kMaxSoundPacketBytes) { return; }

    // Monotonically extend 16-bit RTP sequence to 32-bit so lost audio packets
    // surface as true sequence gaps in SoundDecoder (triggering Opus PLC/FEC).
    if (!hasAudioSeq_) {
        hasAudioSeq_ = true;
        lastAudioRtpSeq_ = rtpSeq;
        extendedAudioSeq_ = 1U;
    } else {
        const auto delta = static_cast<std::int16_t>(rtpSeq - lastAudioRtpSeq_);
        if (delta <= 0) { return; }
        extendedAudioSeq_ += static_cast<std::uint32_t>(delta);
        lastAudioRtpSeq_ = rtpSeq;
    }

    dish::screen::SoundPacket pkt{};
    pkt.seq = extendedAudioSeq_;
    pkt.primaryBytes = static_cast<std::uint16_t>(len);
    pkt.previousBytes = 0U;
    pkt.pcm16 = false;
    std::memcpy(pkt.bytes.data(), opus, len);
    if (soundLink_.packets.push(&pkt, 1U) == 1U) {
        if (callbacks_.soundReady != nullptr) { callbacks_.soundReady(callbacks_.context); }
    }
}

std::uint8_t* MoonlightMediaReceiver::acquireDstThunk(void* ctx, std::size_t requiredBytes,
                                                      std::size_t& outCap) noexcept {
    return static_cast<MoonlightMediaReceiver*>(ctx)->acquireVideoSlotBuffer(requiredBytes, outCap);
}

void MoonlightMediaReceiver::onFrameThunk(
    void* ctx, const moonrtp::VideoReassembler::FrameReady& frame) noexcept {
    static_cast<MoonlightMediaReceiver*>(ctx)->publishVideoFrame(frame);
}

void MoonlightMediaReceiver::onGapThunk(void* ctx, std::uint32_t lostFrame) noexcept {
    static_cast<MoonlightMediaReceiver*>(ctx)->handleVideoGap(lostFrame);
}

void MoonlightMediaReceiver::onOpusThunk(void* ctx, std::uint16_t rtpSeq, const std::uint8_t* opus,
                                         std::size_t len) noexcept {
    static_cast<MoonlightMediaReceiver*>(ctx)->publishAudioPacket(rtpSeq, opus, len);
}

void MoonlightMediaReceiver::drainVideoSocket(std::uint64_t nowUs) noexcept {
    if (config_.videoSockFd < 0) { return; }
    const moonrtp::VideoReassembler::Callbacks videoCbs{
        this,
        &MoonlightMediaReceiver::acquireDstThunk,
        &MoonlightMediaReceiver::onFrameThunk,
        &MoonlightMediaReceiver::onGapThunk,
    };

    for (;;) {
        const int got =
            ::recvmmsg(config_.videoSockFd, videoMsgs_.data(),
                       static_cast<unsigned int>(kVideoRecvBatch), MSG_DONTWAIT, nullptr);
        if (got <= 0) { break; }
        counters_.heardUs.store(nowUs, std::memory_order_relaxed);
        for (int i = 0; i < got; ++i) {
            const auto idx = static_cast<std::size_t>(i);
            const auto n = static_cast<std::size_t>(videoMsgs_[idx].msg_len);
            windowBytes_ += n;
            videoReasm_.pushDatagram(videoBufs_[idx].data(), n, videoCbs);
        }
        if (got < static_cast<int>(kVideoRecvBatch)) { break; }
    }
}

void MoonlightMediaReceiver::drainAudioSocket(std::uint64_t nowUs) noexcept {
    if (config_.audioSockFd < 0) { return; }
    const moonrtp::AudioReassembler::Callbacks audioCbs{
        this,
        &MoonlightMediaReceiver::onOpusThunk,
    };

    for (;;) {
        const int got =
            ::recvmmsg(config_.audioSockFd, audioMsgs_.data(),
                       static_cast<unsigned int>(kAudioRecvBatch), MSG_DONTWAIT, nullptr);
        if (got <= 0) { break; }
        counters_.heardUs.store(nowUs, std::memory_order_relaxed);
        for (int i = 0; i < got; ++i) {
            const auto idx = static_cast<std::size_t>(i);
            const auto n = static_cast<std::size_t>(audioMsgs_[idx].msg_len);
            windowBytes_ += n;
            audioReasm_.pushDatagram(audioBufs_[idx].data(), n, audioCbs);
        }
        if (got < static_cast<int>(kAudioRecvBatch)) { break; }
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
        int videoIdx = -1;
        int audioIdx = -1;
        int wakeIdx = -1;
        if (config_.videoSockFd >= 0) {
            videoIdx = static_cast<int>(nfds);
            fds[nfds].fd = config_.videoSockFd;
            fds[nfds].events = POLLIN;
            ++nfds;
        }
        if (config_.audioSockFd >= 0) {
            audioIdx = static_cast<int>(nfds);
            fds[nfds].fd = config_.audioSockFd;
            fds[nfds].events = POLLIN;
            ++nfds;
        }
        if (wakeFd_ >= 0) {
            wakeIdx = static_cast<int>(nfds);
            fds[nfds].fd = wakeFd_;
            fds[nfds].events = POLLIN;
            ++nfds;
        }

        const std::uint64_t beforePollUs = clock_.nowUs();
        const std::uint64_t nextPingUs = lastPingUs_ + kPingIntervalUs;
        const std::uint64_t nextRateUs = lastRateWindowUs_ + kRateWindowUs;
        const std::uint64_t nextDueUs = std::min(nextPingUs, nextRateUs);
        const std::uint64_t remainUs = nextDueUs > beforePollUs ? (nextDueUs - beforePollUs) : 0ULL;
        const int timeoutMs = static_cast<int>(
            std::min<std::uint64_t>((remainUs + 999ULL) / 1000ULL, kMaxPollTimeoutMs));

        const int ready = ::poll(fds, nfds, timeoutMs);
        const std::uint64_t nowUs = clock_.nowUs();

        if (ready > 0) {
            if (wakeIdx >= 0 && (static_cast<unsigned>(fds[wakeIdx].revents) &
                                 static_cast<unsigned>(POLLIN)) != 0U) {
                screen::drainWakeFd(wakeFd_);
            }
            reclaimReturnedSlots();
            if (videoIdx >= 0 && (static_cast<unsigned>(fds[videoIdx].revents) &
                                  static_cast<unsigned>(POLLIN)) != 0U) {
                drainVideoSocket(nowUs);
            }
            if (audioIdx >= 0 && (static_cast<unsigned>(fds[audioIdx].revents) &
                                  static_cast<unsigned>(POLLIN)) != 0U) {
                drainAudioSocket(nowUs);
            }
        } else {
            reclaimReturnedSlots();
        }

        sendPingsIfDue(nowUs);

        if (nowUs >= lastRateWindowUs_ && (nowUs - lastRateWindowUs_) >= kRateWindowUs) {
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
