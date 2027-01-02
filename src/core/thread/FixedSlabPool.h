// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace dish::thread {

// Lock-free fixed-size slab allocator for hot-path C callbacks (e.g. ENet's ENetCallbacks) that
// must never touch the system heap in steady state. Uses a 64-bit ABA-tagged Treiber freelist
// over static-capacity aligned blocks; requests larger than BlockSize or arriving when the pool
// is exhausted fall back cleanly to std::malloc / std::free and increment fallbackAllocations().
//
// Memory ordering: every modification of head_ is an acq_rel CAS, so by C++20 release sequences
// ([intro.races]/6) all pushes and pops form a single happens-before chain across threads, keeping
// reused block memory data-race-free under ThreadSanitizer.
template <std::size_t BlockSize, std::size_t Capacity> class FixedSlabPool {
    static_assert(BlockSize >= sizeof(void*) && (BlockSize % alignof(std::max_align_t)) == 0U,
                  "BlockSize must be a non-zero multiple of max_align_t");
    static_assert(Capacity >= 2U && Capacity <= 0xFFFFFFFEU,
                  "Capacity must fit in 32-bit slot indices");

  public:
    static constexpr std::size_t kBlockSize = BlockSize;
    static constexpr std::size_t kCapacity = Capacity;

    FixedSlabPool() noexcept {
        for (std::size_t i = 0; i + 1U < Capacity; ++i) {
            next_[i].store(static_cast<std::uint32_t>(i + 1U), std::memory_order_relaxed);
        }
        next_[Capacity - 1U].store(kEmpty, std::memory_order_relaxed);
        head_.store(pack(0U, 0U), std::memory_order_release);
    }

    FixedSlabPool(const FixedSlabPool&) = delete;
    FixedSlabPool& operator=(const FixedSlabPool&) = delete;
    FixedSlabPool(FixedSlabPool&&) = delete;
    FixedSlabPool& operator=(FixedSlabPool&&) = delete;
    ~FixedSlabPool() = default;

    void* allocate(std::size_t size) noexcept {
        if (size <= BlockSize) {
            void* const slot = popSlot();
            if (slot != nullptr) {
                inUse_.fetch_add(1U, std::memory_order_relaxed);
                return slot;
            }
        }
        fallbackAllocs_.fetch_add(1U, std::memory_order_relaxed);
        return std::malloc(size == 0U ? 1U : size);
    }

    void deallocate(void* ptr) noexcept {
        if (ptr == nullptr) { return; }
        std::size_t idx = 0U;
        if (slotIndex(ptr, idx)) {
            inUse_.fetch_sub(1U, std::memory_order_relaxed);
            pushSlot(static_cast<std::uint32_t>(idx));
            return;
        }
        std::free(ptr);
    }

    bool owns(const void* ptr) const noexcept {
        std::size_t idx = 0U;
        return slotIndex(ptr, idx);
    }

    std::size_t inUse() const noexcept { return inUse_.load(std::memory_order_relaxed); }

    std::uint64_t fallbackAllocations() const noexcept {
        return fallbackAllocs_.load(std::memory_order_relaxed);
    }

    void resetFallbackCount() noexcept { fallbackAllocs_.store(0U, std::memory_order_relaxed); }

  private:
    static constexpr std::uint32_t kEmpty = 0xFFFFFFFFU;
    static constexpr std::size_t kCacheLineBytes = 64U;

    struct alignas(std::max_align_t) Block {
        std::array<std::byte, BlockSize> bytes{};
    };
    static_assert(sizeof(Block) == BlockSize);

    static constexpr std::uint64_t pack(std::uint32_t tag, std::uint32_t idx) noexcept {
        return (static_cast<std::uint64_t>(tag) << 32U) | static_cast<std::uint64_t>(idx);
    }

    static constexpr std::uint32_t tagOf(std::uint64_t packed) noexcept {
        return static_cast<std::uint32_t>(packed >> 32U);
    }

    static constexpr std::uint32_t indexOf(std::uint64_t packed) noexcept {
        return static_cast<std::uint32_t>(packed & 0xFFFFFFFFU);
    }

    void* popSlot() noexcept {
        std::uint64_t head = head_.load(std::memory_order_acquire);
        for (;;) {
            const std::uint32_t idx = indexOf(head);
            if (idx == kEmpty) { return nullptr; }
            const std::uint32_t nextIdx = next_[idx].load(std::memory_order_acquire);
            const std::uint64_t desired = pack(tagOf(head) + 1U, nextIdx);
            if (head_.compare_exchange_weak(head, desired, std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
                return blocks_[idx].bytes.data();
            }
        }
    }

    void pushSlot(std::uint32_t idx) noexcept {
        std::uint64_t head = head_.load(std::memory_order_acquire);
        for (;;) {
            next_[idx].store(indexOf(head), std::memory_order_release);
            const std::uint64_t desired = pack(tagOf(head) + 1U, idx);
            if (head_.compare_exchange_weak(head, desired, std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
                return;
            }
        }
    }

    bool slotIndex(const void* ptr, std::size_t& outIdx) const noexcept {
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        const auto base = reinterpret_cast<std::uintptr_t>(blocks_.data());
        const auto end = base + sizeof(blocks_);
        if (addr < base || addr >= end) { return false; }
        const auto offset = static_cast<std::size_t>(addr - base);
        if ((offset % sizeof(Block)) != 0U) { return false; }
        outIdx = offset / sizeof(Block);
        return true;
    }

    alignas(kCacheLineBytes) std::atomic<std::uint64_t> head_{pack(0U, kEmpty)};
    alignas(kCacheLineBytes) std::atomic<std::size_t> inUse_{0U};
    alignas(kCacheLineBytes) std::atomic<std::uint64_t> fallbackAllocs_{0U};
    std::array<std::atomic<std::uint32_t>, Capacity> next_{};
    std::array<Block, Capacity> blocks_{};
};

} // namespace dish::thread
