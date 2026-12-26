// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 16,384-packet sliding anti-replay window with O(words) longest-loss-run scan.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

class ReplayWindow {
  public:
    static constexpr std::uint64_t kSpan = 16384U;

    bool mayAccept(std::uint64_t number) const noexcept {
        if (!any_ || number > highest_) { return true; }
        if (highest_ - number > kSpan) { return false; }
        return !isMarked(number);
    }

    void accept(std::uint64_t number) noexcept {
        if (!any_) {
            any_ = true;
            highest_ = number;
        } else if (number > highest_) {
            forgetBetween(highest_, number);
            highest_ = number;
        }
        words_[wordOf(number)] |= bitOf(number);
    }

    bool any() const noexcept { return any_; }
    std::uint64_t highest() const noexcept { return highest_; }

    // Longest run of missing packet numbers in (after, highest] within the window.
    std::uint32_t longestGapSince(std::uint64_t after) const noexcept {
        if (!any_ || after >= highest_) { return 0U; }
        std::uint64_t number = after + 1U;
        if (highest_ - after > kSpan) { number = highest_ - kSpan; }
        std::uint32_t longest = 0U;
        std::uint32_t run = 0U;
        for (;;) {
            const bool isWordStart = (number % kWordBits) == 0U;
            if (isWordStart && highest_ - number >= kWordBits) {
                if (words_[wordOf(number)] == ~std::uint64_t{0}) {
                    run = 0U;
                    number += kWordBits;
                    continue;
                }
            }
            run = isMarked(number) ? 0U : (run + 1U);
            if (run > longest) { longest = run; }
            if (number == highest_) { break; }
            ++number;
        }
        return longest;
    }

  private:
    static constexpr std::uint64_t kWordBits = 64U;
    static constexpr std::size_t kWords = static_cast<std::size_t>((kSpan / kWordBits) * 2U);

    static constexpr std::size_t wordOf(std::uint64_t number) noexcept {
        return static_cast<std::size_t>((number / kWordBits) % kWords);
    }

    static constexpr std::uint64_t bitOf(std::uint64_t number) noexcept {
        return std::uint64_t{1} << (number % kWordBits);
    }

    bool isMarked(std::uint64_t number) const noexcept {
        return (words_[wordOf(number)] & bitOf(number)) != 0U;
    }

    void forgetBetween(std::uint64_t from, std::uint64_t to) noexcept {
        const std::uint64_t firstWord = (from / kWordBits) + 1U;
        const std::uint64_t lastWord = to / kWordBits;
        if (lastWord < firstWord) { return; }
        if (lastWord - firstWord >= kWords) {
            words_.fill(0U);
            return;
        }
        for (std::uint64_t w = firstWord; w <= lastWord; ++w) {
            words_[static_cast<std::size_t>(w % kWords)] = 0U;
        }
    }

    std::array<std::uint64_t, kWords> words_{};
    std::uint64_t highest_ = 0U;
    bool any_ = false;
};

} // namespace dish::screen
