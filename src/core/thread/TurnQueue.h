// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <atomic>
#include <cstddef>
#include <thread>
#include <type_traits>
#include <utility>

namespace dish::thread {

// Many threads leave items in a ring and one at a time takes them out: whichever of them finds the
// turn free. Nobody waits for it. A thread that finds it taken goes on at once, because the thread
// that has it looks at the ring once more after giving it back.
//
// The turn is only ever exchanged, acq_rel, never stored. Each exchange therefore reads the one
// before it, and everything done before an exchange happens before everything done after a later
// one, on ARM64 as on x86. That is all the protocol needs:
//   - a thread that gets the turn sees all that the threads before it did with it;
//   - a thread that found it taken left its item before that exchange, which the holder's giving
//     back comes after and reads, so the look that follows sees the item. Giving the turn back with
//     a release store would let that look run first, and the item would lie until the next one.
template <typename Ring> class TurnQueue {
  public:
    // `fill` writes the item where it lies; false when the ring is full. takeTurn() has to follow:
    // the item is not anybody's to take out before it.
    template <typename Fill> bool leave(Fill&& fill) noexcept {
        return ring_.push(std::forward<Fill>(fill));
    }

    // Takes out what the ring holds, oldest first, unless another thread is doing it. Runs
    // `finish` once at the end of each acquired turn that consumed at least one item, while the
    // turn is still held (for batch flushing, e.g. a single enet_host_flush per turn). `takeOut`
    // may return void (cost 1) or a std::size_t weight (clamped to >= 1, e.g. 2 for an atomic
    // two-packet command). False when it reached `most` with more items still in the ring: those
    // are the caller's to have taken out elsewhere.
    template <typename TakeOut, typename Finish>
    [[nodiscard]] bool takeTurn(std::size_t most, TakeOut&& takeOut, Finish&& finish) noexcept {
        std::size_t out = 0U;
        while (!taken_.exchange(true, std::memory_order_acq_rel)) {
            const std::size_t before = out;
            auto consumeOne = [&](auto& item) noexcept {
                if constexpr (std::is_void_v<decltype(takeOut(item))>) {
                    takeOut(item);
                    ++out;
                } else {
                    const std::size_t weight = takeOut(item);
                    out += weight == 0U ? 1U : weight;
                }
            };
            while (out < most && ring_.consume(consumeOne)) {}
            if (out > before) { finish(); }
            taken_.exchange(false, std::memory_order_acq_rel);
            if (ring_.empty()) { return true; }
            if (out >= most) { return false; }
        }
        return true;
    }

    template <typename TakeOut>
    [[nodiscard]] bool takeTurn(std::size_t most, TakeOut&& takeOut) noexcept {
        return takeTurn(most, std::forward<TakeOut>(takeOut), []() noexcept {});
    }

    // Waits for the turn, runs `change` with the ring to itself, gives the turn back, and then
    // takes out up to `most` items that were left meanwhile (running `finish` once per turn that
    // consumed items, and returning false when it reached `most` with more left, just as
    // takeTurn() does). For the cold paths and background service threads.
    template <typename Change, typename TakeOut, typename Finish>
    [[nodiscard]] bool alone(Change&& change, std::size_t most, TakeOut&& takeOut,
                             Finish&& finish) {
        while (taken_.exchange(true, std::memory_order_acq_rel)) { std::this_thread::yield(); }
        change(ring_);
        taken_.exchange(false, std::memory_order_acq_rel);
        if (ring_.empty()) { return true; }
        return takeTurn(most, std::forward<TakeOut>(takeOut), std::forward<Finish>(finish));
    }

    template <typename Change, typename TakeOut>
    [[nodiscard]] bool alone(Change&& change, std::size_t most, TakeOut&& takeOut) {
        return alone(std::forward<Change>(change), most, std::forward<TakeOut>(takeOut),
                     []() noexcept {});
    }

  private:
    Ring ring_;
    std::atomic<bool> taken_{false};
};

} // namespace dish::thread
