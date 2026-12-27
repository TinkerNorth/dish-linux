// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free single-producer single-consumer ring buffer supporting single-item
// and contiguous bulk transfers. Uses acquire/release atomic indices only
// (no standalone std::atomic_thread_fence, which GCC rejects under TSan).

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

template <typename T, std::size_t Capacity> class BulkSpscRing {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "BulkSpscRing capacity must be a power of two >= 2");

  public:
    static constexpr std::size_t kCapacity = Capacity;

    bool tryPush(const T& item) noexcept {
        const std::size_t w = write_.load(std::memory_order_relaxed);
        const std::size_t r = read_.load(std::memory_order_acquire);
        if ((w - r) >= Capacity) { return false; }
        storage_[w & kMask] = item;
        write_.store(w + 1U, std::memory_order_release);
        return true;
    }

    bool tryPop(T& item) noexcept {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        const std::size_t w = write_.load(std::memory_order_acquire);
        if (w == r) { return false; }
        item = storage_[r & kMask];
        read_.store(r + 1U, std::memory_order_release);
        return true;
    }

    std::size_t push(const T* items, std::size_t count) noexcept {
        if (count == 0U) { return 0U; }
        if (count == 1U) { return tryPush(*items) ? 1U : 0U; }
        const std::size_t w = write_.load(std::memory_order_relaxed);
        const std::size_t r = read_.load(std::memory_order_acquire);
        const std::size_t freeSlots = Capacity - (w - r);
        const std::size_t take = std::min(count, freeSlots);
        if (take == 0U) { return 0U; }
        const std::size_t offset = w & kMask;
        const std::size_t first = std::min(take, Capacity - offset);
        std::copy_n(items, first, storage_.data() + offset);
        if (take > first) { std::copy_n(items + first, take - first, storage_.data()); }
        write_.store(w + take, std::memory_order_release);
        return take;
    }

    std::size_t pop(T* out, std::size_t count) noexcept {
        if (count == 0U) { return 0U; }
        if (count == 1U) { return tryPop(*out) ? 1U : 0U; }
        const std::size_t r = read_.load(std::memory_order_relaxed);
        const std::size_t w = write_.load(std::memory_order_acquire);
        const std::size_t available = w - r;
        const std::size_t take = std::min(count, available);
        if (take == 0U) { return 0U; }
        const std::size_t offset = r & kMask;
        const std::size_t first = std::min(take, Capacity - offset);
        std::copy_n(storage_.data() + offset, first, out);
        if (take > first) { std::copy_n(storage_.data(), take - first, out + first); }
        read_.store(r + take, std::memory_order_release);
        return take;
    }

    std::size_t depth() const noexcept {
        const std::size_t w = write_.load(std::memory_order_acquire);
        const std::size_t r = read_.load(std::memory_order_acquire);
        return w - r;
    }

    std::size_t freeSpace() const noexcept { return Capacity - depth(); }

    bool empty() const noexcept { return depth() == 0U; }

  private:
    static constexpr std::size_t kMask = Capacity - 1U;

    alignas(64) std::atomic<std::size_t> write_{0U};
    alignas(64) std::atomic<std::size_t> read_{0U};
    std::array<T, Capacity> storage_{};
};

} // namespace dish::screen
