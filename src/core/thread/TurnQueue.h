// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <atomic>
#include <cstddef>
#include <thread>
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

    // Takes out what the ring holds, oldest first, unless another thread is doing it. False when it
    // stopped at `most` items with more there: those are the caller's to have taken out elsewhere.
    template <typename TakeOut>
    [[nodiscard]] bool takeTurn(std::size_t most, TakeOut&& takeOut) noexcept {
        std::size_t out = 0;
        while (!taken_.exchange(true, std::memory_order_acq_rel)) {
            while (out < most && ring_.consume(takeOut)) { ++out; }
            taken_.exchange(false, std::memory_order_acq_rel);
            if (ring_.empty()) { return true; }
            if (out == most) { return false; }
        }
        return true;
    }

    // Waits for the turn, runs `change` with the ring to itself, gives the turn back, and then
    // takes out up to `most` items that were left meanwhile (returning false when it stopped at
    // `most` with more left, just as takeTurn() does). For the cold paths.
    template <typename Change, typename TakeOut>
    [[nodiscard]] bool alone(Change&& change, std::size_t most, TakeOut&& takeOut) {
        while (taken_.exchange(true, std::memory_order_acq_rel)) { std::this_thread::yield(); }
        change(ring_);
        taken_.exchange(false, std::memory_order_acq_rel);
        if (ring_.empty()) { return true; }
        return takeTurn(most, std::forward<TakeOut>(takeOut));
    }

  private:
    Ring ring_;
    std::atomic<bool> taken_{false};
};

} // namespace dish::thread
