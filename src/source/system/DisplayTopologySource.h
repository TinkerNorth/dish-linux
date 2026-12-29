// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only display-topology port and concrete QtGui + Wayland adapter
// so dish_composer never touches <QGuiApplication>, <QScreen>, or
// WaylandVideoHints.h (ERR-R4-09, H7).

#pragma once

#include "core/screen/StreamQuickSettings.h"
#include "source/screen/WaylandVideoHints.h"

#include <QObject>
#include <QPointer>

namespace dish::source::system {

// QtCore-only abstract port consumed by AudioVideoSettingsController and
// implemented by DisplayTopologySource (production) or FakeDisplayTopologyPort
// (unit tests). Accepts QObject* (a QScreen* in GUI callers) so dish_composer
// never references QtGui types.
class IDisplayTopologyPort : public QObject {
    Q_OBJECT

  public:
    explicit IDisplayTopologyPort(QObject* parent = nullptr) : QObject(parent) {}
    ~IDisplayTopologyPort() override = default;

    virtual void setActiveScreenObject(QObject* screenObj) = 0;
    virtual QObject* activeScreenObject() const noexcept = 0;
    virtual dish::screen::DisplayProbeSnapshot probeCurrentDisplay() const = 0;

  Q_SIGNALS:
    void topologyChanged();
};

class DisplayTopologySource final : public IDisplayTopologyPort {
    Q_OBJECT

  public:
    explicit DisplayTopologySource(QObject* parent = nullptr);
    ~DisplayTopologySource() override;

    DisplayTopologySource(const DisplayTopologySource&) = delete;
    DisplayTopologySource& operator=(const DisplayTopologySource&) = delete;

    void setActiveScreenObject(QObject* screenObj) override;
    QObject* activeScreenObject() const noexcept override;
    dish::screen::DisplayProbeSnapshot probeCurrentDisplay() const override;

  private:
    void hookScreenSignals(QObject* screenObj);
    void onTopologyChanged();

    QPointer<QObject> activeScreenObj_;
    source::screen::DisplayCapsSubscription waylandCapsSub_;
};

} // namespace dish::source::system
