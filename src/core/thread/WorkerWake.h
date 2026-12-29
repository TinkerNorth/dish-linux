// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <atomic>
#include <semaphore>

namespace dish::thread {

// The satellite's WorkerWake: a worker sleeps on a counting semaphore that a producer releases only
// after it sees the worker asleep, so a busy stream costs its producer one load and no system call.
// The worker announces it is going to sleep before it checks for work one last time; a producer
// publishes its work before it looks, so one of the two always sees the other (both sequentially
// consistent).
class WorkerWake {
  public:
    void notify() noexcept {
        // Load-before-store eliminates unconditional lock-xchg cache-line
        // bouncing when the worker is already awake, while keeping full Dekker
        // StoreLoad ordering (every producer publishes work with seq_cst before
        // notify()) and 100% GCC/Clang TSan visibility (zero standalone fences).
        if (sleeping_.load(std::memory_order_seq_cst) &&
            sleeping_.exchange(false, std::memory_order_seq_cst)) {
            wake_.release();
        }
    }

    template <typename HasWork> void sleepUnless(HasWork&& hasWork) {
        sleeping_.store(true, std::memory_order_seq_cst);
        const bool waited = !hasWork();
        if (waited) { wake_.acquire(); }
        if (!sleeping_.exchange(false, std::memory_order_seq_cst) && !waited) { wake_.acquire(); }
    }

    // sleepUnless, but no later than `deadline`. A producer that saw this sleep owes it exactly
    // one release, and one that wins the race past the deadline still pays: the sleep takes that
    // release before it returns, so the semaphore is back at zero and the next sleep waits as long
    // as it should.
    template <typename HasWork, typename TimePoint>
    void sleepUnlessUntil(HasWork&& hasWork, const TimePoint& deadline) {
        sleeping_.store(true, std::memory_order_seq_cst);
        const bool tookRelease = !hasWork() && wake_.try_acquire_until(deadline);
        const bool producerFlippedIt = !sleeping_.exchange(false, std::memory_order_seq_cst);
        const bool releaseOwed = producerFlippedIt && !tookRelease;
        if (releaseOwed) { wake_.acquire(); }
    }

  private:
    std::counting_semaphore<> wake_{0};
    std::atomic<bool> sleeping_{false};
};

} // namespace dish::thread
