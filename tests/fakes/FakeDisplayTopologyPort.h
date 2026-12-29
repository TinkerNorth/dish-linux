// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/system/DisplayTopologySource.h"

namespace dish::test {

class FakeDisplayTopologyPort final : public source::system::IDisplayTopologyPort {
  public:
    explicit FakeDisplayTopologyPort(QObject* parent = nullptr) : IDisplayTopologyPort(parent) {}

    void setActiveScreenObject(QObject* screenObj) override { activeScreen_ = screenObj; }
    QObject* activeScreenObject() const noexcept override { return activeScreen_; }
    dish::screen::DisplayProbeSnapshot probeCurrentDisplay() const override { return snapshot_; }

    void setSnapshot(const dish::screen::DisplayProbeSnapshot& snap) {
        snapshot_ = snap;
        Q_EMIT topologyChanged();
    }

  private:
    QObject* activeScreen_ = nullptr;
    dish::screen::DisplayProbeSnapshot snapshot_;
};

} // namespace dish::test
