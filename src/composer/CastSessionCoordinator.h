// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns Cast target discovery, Cast overlay mode toggles, and TV Cast target
// state queries over IScreenControlTransport + ScreenSessionRegistry.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "composer/ScreenSessionRegistry.h"
#include "source/screen/IScreenControlTransport.h"

#include <QObject>
#include <QString>

namespace dish::composer {

class CastSessionCoordinator : public QObject {
    Q_OBJECT

  public:
    CastSessionCoordinator(source::screen::IScreenControlTransport* transport,
                           ScreenSessionRegistry* registry, QObject* parent = nullptr);
    ~CastSessionCoordinator() override = default;

    CastSessionCoordinator(const CastSessionCoordinator&) = delete;
    CastSessionCoordinator& operator=(const CastSessionCoordinator&) = delete;

    QString castTvNameFor(const QString& connectionId) const;
    bool castSentBySelfFor(const QString& connectionId) const;
    QString castOverlayModeFor(const QString& connectionId) const;

    void refreshTargets(const QString& connectionId);
    void setCastOverlay(const QString& connectionId, const QString& mode);
    void recordRequestedCastTarget(const QString& connectionId, const QString& targetId);

  Q_SIGNALS:
    void stateChanged();

  private:
    source::screen::IScreenControlTransport* transport_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
};

} // namespace dish::composer
