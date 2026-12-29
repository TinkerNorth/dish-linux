// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 media-lane receiver state machine (M1..M8): opens encrypted
// datagrams in place, tracks anti-replay & loss runs, reassembles & repairs
// video frames, forwards audio packets, runs M8 WindowedMinimum late-datagram
// detection, and emits PING, PROBE_ACK and 40-byte M7 REPORT datagrams.
// Pure: all timestamps arrive via parameters; zero locks, zero hot allocs.

#pragma once

#include "core/screen/FrameStore.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "core/screen/WindowedMinimum.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

struct LanePort {
    void* context = nullptr;
    void (*send)(void* context, const std::uint8_t* datagram, std::size_t len) = nullptr;
    void (*frameReady)(void* context) = nullptr;
    void (*soundReady)(void* context) = nullptr;
};

class LaneReceiver {
  public:
    static constexpr std::uint64_t kOpeningPingUs = 50'000U;
    static constexpr std::uint64_t kPingUs = 1'000'000U;
    static constexpr std::uint64_t kReportFloorUs = 100'000U;
    static constexpr std::uint64_t kLateMinUs = 10'000U;

    LaneReceiver(const StreamOffer& offer, const StreamKeys& keys, DecoderLink& decoder,
                 SoundLink& sound, ViewerCounters& counters, const LanePort& port);
    LaneReceiver(const LaneReceiver&) = delete;
    LaneReceiver& operator=(const LaneReceiver&) = delete;

    bool isArmed() const noexcept { return armed_; }
    bool isPathLate() const noexcept { return pathLate_; }

    // Safe to call from GUI/control thread on live REST PATCH audio switch;
    // used as fallback when packets arrive from legacy Satellites with bits 2..3 == 00.
    void setAudioChannels(std::uint8_t channels) noexcept {
        const std::uint8_t clamped = (channels == 6U || channels == 8U) ? channels : 2U;
        audioChannels_.store(clamped, std::memory_order_release);
    }
    std::uint8_t audioChannels() const noexcept {
        return audioChannels_.load(std::memory_order_acquire);
    }

    void onDatagram(std::uint8_t* datagram, std::size_t len, std::uint64_t nowUs) noexcept;
    void settle(std::uint64_t nowUs) noexcept;
    std::uint64_t deadlineUs() const noexcept;

  private:
    static constexpr std::uint64_t kBucketUs = 100'000U;
    static constexpr std::size_t kBuckets = 10;

    void onVideo(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept;
    void onAudio(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept;
    void onIdle(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept;
    void onProbe(std::span<const std::uint8_t> inner, std::size_t datagramBytes) noexcept;
    void onPong(std::span<const std::uint8_t> inner, std::uint64_t nowUs) noexcept;
    void onEnd(std::span<const std::uint8_t> inner) noexcept;
    void onCursor(std::span<const std::uint8_t> inner) noexcept;
    void echoAndCheckLate(std::uint32_t sendTimeUs, std::uint64_t nowUs) noexcept;
    void updateLossCounter() noexcept;
    void handOverReady() noexcept;
    void takeFromDecoder() noexcept;
    void noteTheDecoder() noexcept;
    bool mayReportGaps() const noexcept;
    bool wantsKeyframe() const noexcept;
    void noteDecoded(const DecodedFrame& decoded) noexcept;
    void rollBuckets(std::uint64_t nowUs) noexcept;
    void sendPing(std::uint64_t nowUs) noexcept;
    void sendReport(std::uint64_t nowUs) noexcept;
    void fillTimings(ReportMessage& report) const noexcept;
    void send(const std::uint8_t* inner, std::size_t len) noexcept;

    DecoderLink& decoder_;
    SoundLink& sound_;
    ViewerCounters& counters_;
    LanePort port_;
    MediaSeal up_;
    MediaSeal down_;
    bool armed_ = false;
    FrameStore frames_;
    bool hasPicture_ = false;
    std::uint32_t reportEveryFrames_ = 1U;
    std::uint64_t frameIntervalUs_ = 16'667U;
    std::atomic<std::uint8_t> audioChannels_{2U};
    std::uint8_t lastAudioChannels_ = 0U;
    ReplayWindow window_;
    ClockOffset offset_;
    WindowedMinimum oneWayBaseline_;
    std::uint32_t lateClockOrigin_ = 0U;
    bool hasLateOrigin_ = false;
    bool pathLate_ = false;

    std::uint64_t nextPacket_ = 0U;
    std::uint32_t nextPing_ = 1U;
    std::uint64_t nextPingUs_ = 0U;
    std::uint64_t lastReportUs_ = 0U;
    std::uint64_t nextReportUs_ = kReportFloorUs;
    std::uint64_t completedAtReport_ = 0U;
    bool reportNow_ = false;
    bool takesKeyframe_ = false;
    bool behind_ = false;
    bool ended_ = false;

    std::uint32_t received_ = 0U;
    std::uint64_t totalReceived_ = 0ULL;
    std::uint32_t echoSendTimeUs_ = 0U;
    std::uint64_t echoAcceptedUs_ = 0U;
    bool hasEcho_ = false;
    bool hasPrevTransit_ = false;
    std::uint32_t prevTransitDiff_ = 0U;
    std::uint64_t jitterQ4_ = 0ULL;

    std::uint32_t ackFrame_ = 0U;
    std::uint32_t ackMask_ = 0U;
    std::uint16_t pipelineUs_ = 0U;
    std::uint16_t decode10us_ = 0U;

    std::array<std::uint64_t, kBuckets> bucketBytes_{};
    std::array<std::uint64_t, kBuckets> bucketShown_{};
    std::array<std::uint64_t, kBuckets> bucketHighest_{};
    std::array<std::uint64_t, kBuckets> bucketReceivedSnap_{};
    std::size_t bucket_ = 0;
    std::uint64_t nextBucketUs_ = kBucketUs;

    std::array<std::uint8_t, kReportMaxBytes> inner_{};
    std::array<std::uint8_t, kReportMaxBytes + kMediaOverheadBytes> outgoing_{};

    // Pre-allocated scratch buffer for multi-chunk custom RGBA cursor shapes
    // (0x07 CURSOR downlink) — zero allocations on MediaReceive.
    std::uint16_t cursorAssemblingGen_ = 0U;
    std::uint16_t cursorAssemblingW_ = 0U;
    std::uint16_t cursorAssemblingH_ = 0U;
    std::uint16_t cursorAssemblingHotX_ = 0U;
    std::uint16_t cursorAssemblingHotY_ = 0U;
    std::uint8_t cursorAssemblingTotal_ = 0U;
    std::uint8_t cursorAssemblingGot_ = 0U;
    std::size_t cursorAssemblingBytes_ = 0U;
    std::array<std::uint8_t, CursorShapeSnapshot::kMaxRgbaBytes> cursorAssemblingRgba_{};
};

} // namespace dish::screen
