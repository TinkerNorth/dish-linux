// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "architecture/TrackedMutex.h"

#include <QRunnable>
#include <QThreadPool>

#include <atomic>
#include <cstddef>
#include <deque>
#include <memory>

namespace dish::net {

class SatelliteClient;

// Closes the session clients a session lets go of, on a dedicated single-thread
// QThreadPool. Closing a client joins its heartbeat and receive threads, up to
// a heartbeat chunk and a receive wait of 100 ms each, which the GUI thread
// that tears a session down must not sit through. Shared by a manager and its
// sessions, so it outlives the last session that hands it a client.
class ClientReaper {
  public:
    ClientReaper();
    // Waits for every queued client to finish closing before destroying.
    ~ClientReaper();

    ClientReaper(const ClientReaper&) = delete;
    ClientReaper& operator=(const ClientReaper&) = delete;
    ClientReaper(ClientReaper&&) = delete;
    ClientReaper& operator=(ClientReaper&&) = delete;

    // Any thread; returns at once. The reaper closes the client and drops its reference to it.
    void retire(std::shared_ptr<SatelliteClient> client);

    // Returns once every client retired before the call is closed.
    void drain();

    std::size_t pendingCount() const noexcept { return pending_.load(std::memory_order_acquire); }

  private:
    class Worker final : public QRunnable {
      public:
        explicit Worker(ClientReaper* owner) : owner_(owner) { setAutoDelete(false); }
        void run() override { owner_->processQueue(); }

      private:
        ClientReaper* const owner_;
    };

    void processQueue();

    thread::TrackedMutex mtx_{"wifi.reaper"};
    std::deque<std::shared_ptr<SatelliteClient>> queue_;
    bool workerScheduled_ = false;
    std::atomic<std::size_t> pending_{0U};
    Worker worker_{this};
    QThreadPool pool_;
};

} // namespace dish::net
