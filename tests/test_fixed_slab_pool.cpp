// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/thread/FixedSlabPool.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

using dish::thread::FixedSlabPool;

TEST_CASE("FixedSlabPool allocates aligned blocks with zero fallback while within capacity",
          "[slab-pool]") {
    FixedSlabPool<128, 16> pool;
    std::array<void*, 16> ptrs{};

    for (std::size_t i = 0; i < ptrs.size(); ++i) {
        ptrs[i] = pool.allocate(64);
        REQUIRE(ptrs[i] != nullptr);
        CHECK(pool.owns(ptrs[i]));
        CHECK((reinterpret_cast<std::uintptr_t>(ptrs[i]) % alignof(std::max_align_t)) == 0U);
        std::memset(ptrs[i], static_cast<int>(i + 1U), 64);
    }
    CHECK(pool.inUse() == 16U);
    CHECK(pool.fallbackAllocations() == 0U);

    // Exhausted pool falls back to malloc without failing.
    void* overflow = pool.allocate(64);
    REQUIRE(overflow != nullptr);
    CHECK_FALSE(pool.owns(overflow));
    CHECK(pool.fallbackAllocations() == 1U);
    pool.deallocate(overflow);

    // Oversized allocation also falls back cleanly.
    void* big = pool.allocate(256);
    REQUIRE(big != nullptr);
    CHECK_FALSE(pool.owns(big));
    CHECK(pool.fallbackAllocations() == 2U);
    pool.deallocate(big);

    // Null deallocate is a safe no-op.
    pool.deallocate(nullptr);

    for (void* ptr : ptrs) { pool.deallocate(ptr); }
    CHECK(pool.inUse() == 0U);

    // Freed blocks are reused without further fallbacks.
    pool.resetFallbackCount();
    void* reused = pool.allocate(128);
    REQUIRE(reused != nullptr);
    CHECK(pool.owns(reused));
    CHECK_FALSE(pool.owns(static_cast<std::byte*>(reused) + 1));
    CHECK(pool.fallbackAllocations() == 0U);
    pool.deallocate(reused);
    CHECK(pool.inUse() == 0U);

    // Zero-size requests still return a valid, owned, aligned block.
    void* zeroSized = pool.allocate(0U);
    REQUIRE(zeroSized != nullptr);
    CHECK(pool.owns(zeroSized));
    CHECK((reinterpret_cast<std::uintptr_t>(zeroSized) % alignof(std::max_align_t)) == 0U);
    CHECK_FALSE(pool.owns(static_cast<std::byte*>(zeroSized) + 1));
    CHECK(pool.fallbackAllocations() == 0U);
    pool.deallocate(zeroSized);
    CHECK(pool.inUse() == 0U);
}

TEST_CASE("FixedSlabPool survives concurrent multi-thread ABA stress with zero corruption",
          "[slab-pool]") {
    constexpr std::size_t kThreads = 4;
    constexpr std::size_t kSlotsPerThread = 8;
    constexpr int kRounds = 25'000;
    FixedSlabPool<128, 64> pool;
    std::atomic<bool> corrupted{false};

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (std::size_t tid = 0; tid < kThreads; ++tid) {
        workers.emplace_back([&pool, &corrupted, tid] {
            std::array<void*, kSlotsPerThread> held{};
            const auto tag = static_cast<std::uint8_t>(0x30U + tid);
            for (int r = 0; r < kRounds; ++r) {
                for (std::size_t i = 0; i < kSlotsPerThread; ++i) {
                    held[i] = pool.allocate(96);
                    if (held[i] == nullptr) {
                        corrupted.store(true, std::memory_order_relaxed);
                        continue;
                    }
                    std::memset(held[i], tag, 96);
                }
                for (std::size_t i = 0; i < kSlotsPerThread; ++i) {
                    if (held[i] == nullptr) { continue; }
                    const auto* bytes = static_cast<const std::uint8_t*>(held[i]);
                    for (std::size_t b = 0; b < 96; ++b) {
                        if (bytes[b] != tag) {
                            corrupted.store(true, std::memory_order_relaxed);
                            break;
                        }
                    }
                    pool.deallocate(held[i]);
                    held[i] = nullptr;
                }
            }
        });
    }
    for (auto& w : workers) { w.join(); }

    CHECK_FALSE(corrupted.load());
    CHECK(pool.inUse() == 0U);
    CHECK(pool.fallbackAllocations() == 0U);
}
