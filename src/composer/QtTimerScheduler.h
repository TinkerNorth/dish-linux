// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production QtCore QTimer-backed ITimerScheduler so dish_composer
// coordinators use QTimer in production and ManualScheduler in < 1 ms tests.

#pragma once

#include "core/ports/IClock.h"

#include <QObject>
#include <QTimer>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>

namespace dish::composer {

class QtTimerScheduler final : public QObject, public ports::ITimerScheduler {
    Q_OBJECT

  public:
    explicit QtTimerScheduler(QObject* parent = nullptr) : QObject(parent) {}
    ~QtTimerScheduler() override { cancelAll(); }

    QtTimerScheduler(const QtTimerScheduler&) = delete;
    QtTimerScheduler& operator=(const QtTimerScheduler&) = delete;

    ports::TimerHandle scheduleOnce(std::int64_t delayMs, std::function<void()> fn) override {
        return createTimer(delayMs, /*singleShot=*/true, std::move(fn));
    }

    ports::TimerHandle scheduleRepeating(std::int64_t periodMs, std::function<void()> fn) override {
        return createTimer(std::max<std::int64_t>(1, periodMs), /*singleShot=*/false,
                           std::move(fn));
    }

    void cancel(ports::TimerHandle handle) override {
        if (!handle.valid()) { return; }
        const auto it = timers_.find(handle.id);
        if (it == timers_.end()) { return; }
        if (it->second != nullptr) { it->second->stop(); }
        timers_.erase(it);
    }

    void cancelAll() {
        for (auto& [id, timer] : timers_) {
            static_cast<void>(id);
            if (timer != nullptr) { timer->stop(); }
        }
        timers_.clear();
    }

  private:
    ports::TimerHandle createTimer(std::int64_t ms, bool singleShot, std::function<void()> fn) {
        const std::uint64_t id = ++nextId_;
        auto timer = std::make_unique<QTimer>(nullptr);
        timer->setSingleShot(singleShot);
        timer->setInterval(static_cast<int>(std::clamp<std::int64_t>(ms, 0, 2'147'483'647LL)));
        QTimer* raw = timer.get();
        timers_.emplace(id, std::move(timer));
        QObject::connect(raw, &QTimer::timeout, this,
                         [this, id, singleShot, cb = std::move(fn)]() mutable {
                             if (singleShot) {
                                 auto localCb = std::move(cb);
                                 timers_.erase(id);
                                 if (localCb) { localCb(); }
                                 return;
                             }
                             if (cb) { cb(); }
                         });
        raw->start();
        return ports::TimerHandle{id};
    }

    std::uint64_t nextId_ = 0ULL;
    std::unordered_map<std::uint64_t, std::unique_ptr<QTimer>> timers_;
};

} // namespace dish::composer
