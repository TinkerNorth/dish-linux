// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/DisplayTopologySource.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>

namespace dish::source::system {

DisplayTopologySource::DisplayTopologySource(QObject* parent) : IDisplayTopologyPort(parent) {
    if (auto* guiApp = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        QObject::connect(guiApp, &QGuiApplication::screenAdded, this, [this](QScreen* scr) {
            hookScreenSignals(scr);
            onTopologyChanged();
        });
        QObject::connect(guiApp, &QGuiApplication::screenRemoved, this, [this](QScreen* scr) {
            if (activeScreenObj_.data() == scr) { activeScreenObj_.clear(); }
            onTopologyChanged();
        });
        QObject::connect(guiApp, &QGuiApplication::primaryScreenChanged, this,
                         [this](QScreen* scr) {
                             hookScreenSignals(scr);
                             onTopologyChanged();
                         });
        for (QScreen* scr : QGuiApplication::screens()) { hookScreenSignals(scr); }
    }

    QPointer<DisplayTopologySource> selfPtr(this);
    waylandCapsSub_ = source::screen::addDisplayCapabilitiesChangedObserver([selfPtr]() {
        if (auto* const self = selfPtr.data(); self != nullptr) { self->onTopologyChanged(); }
    });
}

DisplayTopologySource::~DisplayTopologySource() { waylandCapsSub_.reset(); }

void DisplayTopologySource::hookScreenSignals(QObject* screenObj) {
    auto* screen = qobject_cast<QScreen*>(screenObj);
    if (screen == nullptr) { return; }
    QObject::connect(screen, &QScreen::refreshRateChanged, this,
                     &DisplayTopologySource::onTopologyChanged, Qt::UniqueConnection);
    QObject::connect(screen, &QScreen::geometryChanged, this,
                     &DisplayTopologySource::onTopologyChanged, Qt::UniqueConnection);
}

void DisplayTopologySource::onTopologyChanged() {
    source::screen::invalidateDisplayColorProbeCache();
    Q_EMIT topologyChanged();
}

void DisplayTopologySource::setActiveScreenObject(QObject* screenObj) {
    if (activeScreenObj_.data() == screenObj) { return; }
    activeScreenObj_ = screenObj;
    hookScreenSignals(screenObj);
    onTopologyChanged();
}

QObject* DisplayTopologySource::activeScreenObject() const noexcept {
    return activeScreenObj_.data();
}

dish::screen::DisplayProbeSnapshot DisplayTopologySource::probeCurrentDisplay() const {
    auto* const screen = qobject_cast<QScreen*>(activeScreenObj_.data());
    const source::screen::DisplayColorProbeInfo probe =
        source::screen::probeDisplayColorForScreen(screen);
    dish::screen::DisplayProbeSnapshot snap;
    snap.width = probe.width;
    snap.height = probe.height;
    snap.refreshHz = probe.refreshHz;
    snap.hdr10 = probe.hdr10;
    snap.maxLuminanceNits = probe.maxLuminanceNits;
    return snap;
}

} // namespace dish::source::system
