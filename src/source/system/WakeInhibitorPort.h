// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only abstract port for wake inhibition so dish_composer never
// pulls <QDBusUnixFileDescriptor> from WakeInhibitor.h.

#pragma once

#include "core/reducer/KeepAwake.h"

#include <QObject>
#include <QString>

namespace dish::source {

// Abstract so tests can pin the lifecycle without a live session bus.
class WakeInhibitor : public QObject {
    Q_OBJECT
  public:
    explicit WakeInhibitor(QObject* parent = nullptr) : QObject(parent) {}
    ~WakeInhibitor() override = default;

    // Idempotent and absolute: callers pass the hold they want, not a delta.
    virtual void apply(const reducer::KeepAwakeHold& hold, const QString& reason) = 0;
    // What was actually achieved, which a refused lock makes less than asked.
    virtual reducer::KeepAwakeHold held() const = 0;
};

} // namespace dish::source
