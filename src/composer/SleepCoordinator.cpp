// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SleepCoordinator.h"

#include "composer/ConnectionCoordinator.h"
#include "source/screen/ScreenSessionManager.h"
#include "source/system/SleepMonitor.h"

#include <utility>

namespace dish::composer {

SleepCoordinator::SleepCoordinator(source::SleepMonitor* monitor,
                                   ConnectionCoordinator* connections,
                                   source::screen::ScreenSessionManager* screenManager,
                                   QObject* parent)
    : QObject(parent), screenManager_(screenManager) {
    sink_ = [this, connections](reducer::SleepEffect effect) {
        switch (effect) {
        case reducer::SleepEffect::None:
            break;
        case reducer::SleepEffect::TearDown:
            // Pause active UDP 9880 / VA-API / PipeWire cleanly BEFORE
            // tearing down connections so Steam Deck sleep takes <1.5 s.
            if (screenManager_ != nullptr) { screenManager_->prepareForSleep(); }
            if (connections != nullptr) { connections->prepareForSleep(); }
            break;
        case reducer::SleepEffect::Reconnect:
            if (connections != nullptr) { connections->resumeFromSleep(); }
            if (screenManager_ != nullptr) { screenManager_->resumeFromSleep(); }
            break;
        }
    };
    if (monitor != nullptr) {
        QObject::connect(monitor, &source::SleepMonitor::preparingForSleep, this,
                         &SleepCoordinator::onPreparingForSleep);
    }
}

SleepCoordinator::SleepCoordinator(source::SleepMonitor* monitor, EffectSink sink, QObject* parent)
    : QObject(parent), sink_(std::move(sink)) {
    if (monitor == nullptr) { return; }
    QObject::connect(monitor, &source::SleepMonitor::preparingForSleep, this,
                     &SleepCoordinator::onPreparingForSleep);
}

void SleepCoordinator::onPreparingForSleep(bool starting) {
    const auto prev = phase_;
    const auto reduction = reducer::reduceSleepCycle(phase_, starting);
    phase_ = reduction.next;
    if (phase_ != prev) { emit sleepStateChanged(phase_ == reducer::SleepPhase::Suspending); }
    if (reduction.effect == reducer::SleepEffect::None) { return; }
    if (sink_) { sink_(reduction.effect); }
}

} // namespace dish::composer
