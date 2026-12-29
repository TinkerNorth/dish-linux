// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only abstract port for system sleep notifications so
// dish_composer never pulls <QDBusUnixFileDescriptor> from SleepMonitor.h.

#pragma once

#include <QObject>

namespace dish::source {

class SleepMonitor : public QObject {
    Q_OBJECT
  public:
    explicit SleepMonitor(QObject* parent = nullptr) : QObject(parent) {}
    ~SleepMonitor() override = default;

    virtual void start() = 0;
    virtual void stop() = 0;

  signals:
    void preparingForSleep(bool starting);
};

} // namespace dish::source
