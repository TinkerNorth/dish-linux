// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/ports/IClock.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace dish::test {

class FakeClock final : public ports::IClock {
  public:
    explicit FakeClock(std::int64_t initialMs = 1'000'000LL) noexcept : nowMs_(initialMs) {}

    std::int64_t nowMs() const noexcept override { return nowMs_; }
    std::int64_t nowUs() const noexcept override { return nowMs_ * 1'000LL; }
    void setMs(std::int64_t ms) noexcept { nowMs_ = ms; }
    void advanceMs(std::int64_t deltaMs) noexcept { nowMs_ += deltaMs; }

  private:
    std::int64_t nowMs_ = 0;
};

class ManualScheduler final : public ports::ITimerScheduler {
  public:
    explicit ManualScheduler(FakeClock* clock) noexcept : clock_(clock) {}

    ports::TimerHandle scheduleOnce(std::int64_t delayMs, std::function<void()> cb) override {
        const std::uint64_t id = ++nextId_;
        const std::int64_t due = nowMs() + std::max<std::int64_t>(0, delayMs);
        entries_.push_back(Entry{id, due, 0, false, std::move(cb)});
        return ports::TimerHandle{id};
    }

    ports::TimerHandle scheduleRepeating(std::int64_t intervalMs,
                                         std::function<void()> cb) override {
        const std::uint64_t id = ++nextId_;
        const std::int64_t step = std::max<std::int64_t>(1, intervalMs);
        entries_.push_back(Entry{id, nowMs() + step, step, true, std::move(cb)});
        return ports::TimerHandle{id};
    }

    void cancel(ports::TimerHandle handle) override {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [&](const Entry& e) { return e.id == handle.id; }),
                       entries_.end());
    }

    std::size_t pendingCount() const noexcept { return entries_.size(); }

    void advanceAndRun(std::int64_t deltaMs) {
        if (clock_ != nullptr) { clock_->advanceMs(deltaMs); }
        runDue();
    }

    void runDue() {
        const std::int64_t now = nowMs();
        for (;;) {
            auto it = std::find_if(entries_.begin(), entries_.end(),
                                   [now](const Entry& e) { return e.dueMs <= now; });
            if (it == entries_.end()) { break; }
            std::function<void()> cb;
            if (it->repeating) {
                it->dueMs = now + it->intervalMs;
                cb = it->cb;
            } else {
                cb = std::move(it->cb);
                entries_.erase(it);
            }
            if (cb) { cb(); }
        }
    }

  private:
    struct Entry {
        std::uint64_t id = 0ULL;
        std::int64_t dueMs = 0;
        std::int64_t intervalMs = 0;
        bool repeating = false;
        std::function<void()> cb;
    };

    std::int64_t nowMs() const noexcept { return clock_ != nullptr ? clock_->nowMs() : 0; }

    FakeClock* clock_ = nullptr;
    std::uint64_t nextId_ = 0ULL;
    std::vector<Entry> entries_;
};

} // namespace dish::test
