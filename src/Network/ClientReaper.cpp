// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/ClientReaper.h"

#include "Network/SatelliteClient.h"

#include <mutex>
#include <utility>

namespace dish::net {

ClientReaper::ClientReaper() { pool_.setMaxThreadCount(1); }

ClientReaper::~ClientReaper() { drain(); }

void ClientReaper::retire(std::shared_ptr<SatelliteClient> client) {
    if (!client) { return; }
    bool startWorker = false;
    {
        const std::lock_guard<thread::TrackedMutex> lock(mtx_);
        queue_.push_back(std::move(client));
        pending_.fetch_add(1U, std::memory_order_release);
        if (!workerScheduled_) {
            workerScheduled_ = true;
            startWorker = true;
        }
    }
    if (startWorker) { pool_.start(&worker_); }
}

void ClientReaper::processQueue() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Other);
    for (;;) {
        std::shared_ptr<SatelliteClient> next;
        {
            const std::lock_guard<thread::TrackedMutex> lock(mtx_);
            if (queue_.empty()) {
                workerScheduled_ = false;
                return;
            }
            next = std::move(queue_.front());
            queue_.pop_front();
        }
        next->closeSocket();
        // Release our shared_ptr BEFORE decrementing pending_ so drain() and
        // pendingCount() never observe zero while ~SatelliteClient() is running.
        next.reset();
        pending_.fetch_sub(1U, std::memory_order_release);
    }
}

void ClientReaper::drain() {
    pool_.waitForDone();
    // Acquire mtx_ and pending_ so TSan (which does not instrument libQt6Core's
    // internal QThreadPool condvar) observes the happens-before edge before
    // ~ClientReaper() destroys members.
    { const std::lock_guard<thread::TrackedMutex> lock(mtx_); }
    (void)pending_.load(std::memory_order_acquire);
}

} // namespace dish::net
