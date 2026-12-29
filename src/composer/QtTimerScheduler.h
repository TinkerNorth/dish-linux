// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production QtCore QTimer-backed ITimerScheduler so dish_composer
// coordinators use QTimer in production and ManualScheduler in < 1 ms tests.

#pragma once

#include "core/ports/IClock.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cstdint>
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
        QPointer<QTimer> timer = it->second;
        timers_.erase(it);
        if (timer != nullptr) {
            timer->stop();
            timer->disconnect(this);
            timer->deleteLater();
        }
    }

    void cancelAll() {
        auto timers = std::move(timers_);
        timers_.clear();
        for (auto& [id, timer] : timers) {
            static_cast<void>(id);
            if (timer != nullptr) {
                timer->stop();
                timer->disconnect(this);
                timer->deleteLater();
            }
        }
    }

  private:
    ports::TimerHandle createTimer(std::int64_t ms, bool singleShot, std::function<void()> fn) {
        const std::uint64_t id = ++nextId_;
        auto* timer = new QTimer(this);
        timer->setSingleShot(singleShot);
        timer->setInterval(static_cast<int>(std::clamp<std::int64_t>(ms, 0, 2'147'483'647LL)));
        timers_.emplace(id, QPointer<QTimer>(timer));
        QObject::connect(timer, &QTimer::timeout, this,
                         [this, id, singleShot, cb = std::move(fn)]() mutable {
                             if (singleShot) {
                                 auto localCb = std::move(cb);
                                 cancel(ports::TimerHandle{id});
                                 if (localCb) { localCb(); }
                                 return;
                             }
                             if (cb) { cb(); }
                         });
        timer->start();
        return ports::TimerHandle{id};
    }

    std::uint64_t nextId_ = 0ULL;
    std::unordered_map<std::uint64_t, QPointer<QTimer>> timers_;
};

} // namespace dish::composer
