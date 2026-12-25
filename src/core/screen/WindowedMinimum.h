// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 10-second sliding minimum across 10 fixed 1-second buckets (zero heap
// allocations), used by M8 late-datagram reporting to establish the one-way
// delay baseline over the last 10 s.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace dish::screen {

class WindowedMinimum {
  public:
    static constexpr std::uint64_t kWindowUs = 10'000'000U;

    void add(std::int64_t value, std::uint64_t nowUs) noexcept {
        const std::uint64_t slot = (nowUs / kBucketUs) + 1U;
        Bucket& bucket = buckets_[static_cast<std::size_t>(slot % kBuckets)];
        if (bucket.slot != slot) {
            bucket = Bucket{slot, value};
        } else {
            bucket.minimum = std::min(bucket.minimum, value);
        }
    }

    std::optional<std::int64_t> value(std::uint64_t nowUs) const noexcept {
        const std::uint64_t newest = (nowUs / kBucketUs) + 1U;
        std::optional<std::int64_t> smallest;
        for (const Bucket& bucket : buckets_) {
            if (bucket.slot == 0U || bucket.slot + kBuckets <= newest) { continue; }
            smallest = smallest.has_value() ? std::min(*smallest, bucket.minimum) : bucket.minimum;
        }
        return smallest;
    }

    void reset() noexcept { buckets_.fill(Bucket{}); }

  private:
    static constexpr std::size_t kBuckets = 10;
    static constexpr std::uint64_t kBucketUs = kWindowUs / kBuckets;

    struct Bucket {
        std::uint64_t slot = 0U; // time / kBucketUs + 1; 0 is empty
        std::int64_t minimum = 0;
    };

    std::array<Bucket, kBuckets> buckets_{};
};

} // namespace dish::screen
