// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tracks decoder backlog (BEHIND, M6), per-picture decode time (decode10us,
// M7), and 2-second decoder stall watchdog by the Protocol 6 contract
// ("A viewer that is behind"). Pure: all timestamps are supplied by the caller.

#pragma once

#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

class DecoderLoad {
  public:
    static constexpr std::uint64_t kNever = UINT64_MAX;
    static constexpr std::uint32_t kWaitingAtPicture = 2U;
    static constexpr std::uint32_t kWaitingAtAnyTime = 4U;
    static constexpr std::uint64_t kLongestBehindUs = 100'000U;
    static constexpr std::uint64_t kStoppedAfterUs = 2'000'000U;
    static constexpr std::uint32_t kMostHeldAtFirst = 3U;
    static constexpr std::size_t kDecodeSamples = 4;
    static constexpr std::uint64_t kDecodeSampleTtlUs = 2'000'000U;

    void startOver() noexcept { *this = DecoderLoad{}; }

    void given(std::uint32_t frame, std::uint64_t nowUs) noexcept {
        if (count_ == kMostFollowed) { forgetOldest(); }
        frames_[(first_ + count_) % kMostFollowed] = frame;
        ++count_;
        if (givenAtUs_ == kNever) { givenAtUs_ = nowUs; }
        lastGivenUs_ = nowUs;
        givenSinceTaught_ = true;
    }

    // One picture left the decoder at `nowUs`. Any older tracked frame the
    // decoder dropped internally is retired with it.
    void left(std::uint32_t frame, std::uint64_t nowUs) noexcept {
        std::size_t at = 0;
        while (at < count_ && frames_[(first_ + at) % kMostFollowed] != frame) { ++at; }
        const std::size_t gone = (at == count_) ? std::min<std::size_t>(count_, 1) : (at + 1);
        for (std::size_t i = 0; i < gone; ++i) { forgetOldest(); }
        if (oneWaited_ && lastLeftUs_ != kNever && nowUs >= lastLeftUs_) {
            recordDecodeTime(nowUs, nowUs - lastLeftUs_);
        }
        lastLeftUs_ = nowUs;
        hasLeft_ = true;
    }

    // Evaluates BEHIND and decode-wait state after processing input/output at
    // `nowUs`. `atTheDoor` is the number of ready frames waiting to enter.
    void judge(std::size_t atTheDoor, std::uint64_t nowUs) noexcept {
        const auto held = static_cast<std::uint32_t>(count_ + atTheDoor);
        if (hasLeft_) {
            hasLeft_ = false;
            learnFrom(held, nowUs);
            givenAtUs_ = (count_ == 0U && atTheDoor == 0U) ? kNever : nowUs;
            behindSinceUs_ = nowUs;
            const std::uint32_t waiting = held > keepsUpWith_ ? (held - keepsUpWith_) : 0U;
            oneWaited_ = waiting != 0U;
            behind_ = waiting >= kWaitingAtPicture;
            return;
        }
        if (givenAtUs_ == kNever && atTheDoor != 0U) { givenAtUs_ = nowUs; }
        if (!behind_ && returnsPictures_ && held >= keepsUpWith_ + kWaitingAtAnyTime) {
            behind_ = true;
            behindSinceUs_ = nowUs;
        }
        if (behind_ && nowUs >= behindSinceUs_ && (nowUs - behindSinceUs_) >= kLongestBehindUs) {
            teach(held);
        }
    }

    bool isBehind() const noexcept { return behind_; }
    bool returnsPictures() const noexcept { return returnsPictures_; }
    std::uint32_t keepsUpWith() const noexcept { return keepsUpWith_; }

    // Mean of the last 4 measured decode times within 2 s, in units of 10 us,
    // saturated at 65535; 0 when no valid samples exist.
    std::uint16_t decode10us(std::uint64_t nowUs) const noexcept {
        std::uint64_t sum = 0;
        std::uint64_t validCount = 0;
        for (std::size_t i = 0; i < decodeCount_; ++i) {
            const DecodeSample& s = decodeSamples_[i];
            if (nowUs >= s.atUs && (nowUs - s.atUs) <= kDecodeSampleTtlUs) {
                sum += s.tookUs;
                ++validCount;
            }
        }
        if (validCount == 0U) { return 0U; }
        return saturate16((sum / validCount) / 10U);
    }

    bool hasStopped(std::uint64_t nowUs) const noexcept {
        return givenAtUs_ != kNever && nowUs >= givenAtUs_ &&
               (nowUs - givenAtUs_) >= kStoppedAfterUs;
    }

    std::uint64_t nextUs() const noexcept {
        const std::uint64_t stopped =
            (givenAtUs_ == kNever) ? kNever : (givenAtUs_ + kStoppedAfterUs);
        return behind_ ? std::min(stopped, behindSinceUs_ + kLongestBehindUs) : stopped;
    }

  private:
    static constexpr std::size_t kMostFollowed = 128;

    struct DecodeSample {
        std::uint64_t atUs = 0U;
        std::uint64_t tookUs = 0U;
    };

    void forgetOldest() noexcept {
        first_ = (first_ + 1U) % kMostFollowed;
        --count_;
    }

    void recordDecodeTime(std::uint64_t atUs, std::uint64_t tookUs) noexcept {
        decodeSamples_[decodeNext_] = DecodeSample{atUs, tookUs};
        decodeNext_ = (decodeNext_ + 1U) % kDecodeSamples;
        if (decodeCount_ < kDecodeSamples) { ++decodeCount_; }
    }

    void learnFrom(std::uint32_t held, std::uint64_t nowUs) noexcept {
        if (!returnsPictures_) {
            returnsPictures_ = true;
            keepsUpWith_ = std::min(held, kMostHeldAtFirst);
            return;
        }
        const bool isSpurred =
            givenSinceTaught_ && nowUs >= lastGivenUs_ && (nowUs - lastGivenUs_) < kLongestBehindUs;
        if (isTaught_ && !isSpurred) { keepsUpWith_ = beforeTaught_; }
        keepsUpWith_ = std::min(keepsUpWith_, held);
        isTaught_ = isTaught_ && keepsUpWith_ > beforeTaught_;
    }

    void teach(std::uint32_t held) noexcept {
        if (!isTaught_) { beforeTaught_ = keepsUpWith_; }
        keepsUpWith_ = held;
        isTaught_ = true;
        givenSinceTaught_ = false;
        behind_ = false;
    }

    std::array<std::uint32_t, kMostFollowed> frames_{};
    std::size_t first_ = 0;
    std::size_t count_ = 0;
    std::uint32_t keepsUpWith_ = 0;
    std::uint32_t beforeTaught_ = 0;
    std::uint64_t givenAtUs_ = kNever;
    std::uint64_t lastGivenUs_ = 0;
    std::uint64_t behindSinceUs_ = 0;
    std::uint64_t lastLeftUs_ = kNever;
    std::array<DecodeSample, kDecodeSamples> decodeSamples_{};
    std::size_t decodeCount_ = 0;
    std::size_t decodeNext_ = 0;
    bool returnsPictures_ = false;
    bool hasLeft_ = false;
    bool oneWaited_ = false;
    bool behind_ = false;
    bool isTaught_ = false;
    bool givenSinceTaught_ = false;
};

} // namespace dish::screen
